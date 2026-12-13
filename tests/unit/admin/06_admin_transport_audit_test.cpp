#define BOOST_TEST_MODULE admin_transport_audit_test
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <boost/asio/ip/address.hpp>
#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_session_middleware.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/i_admin_audit_repository.hpp"
#include "url_shortener/storage/i_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: unit (transport auth audit events, threat model R16/C7/#2).
// Scenario: logout and middleware permission_denied rows are written into the
//   unified admin_audit_log, carry a hashed peer, and deny rows are
//   rate-bounded to at most one per (peer, reason) per window.
// Boundaries: unauthenticated deny flood, logout event, hashed source IP.
// On failure first check: AdminAuthService::logout and AdminSessionMiddleware
//   deny-path emit via PersistentAuditSink::recordTransportEventBounded.

namespace bhttp = boost::beast::http;
using url_shortener::admin::AdminAuthService;
using url_shortener::admin::AdminSessionMiddleware;
using url_shortener::admin::PersistentAuditSink;
using url_shortener::storage::AdminAuditPage;
using url_shortener::storage::AdminAuditQuery;
using url_shortener::storage::inmemory::InMemoryAdminAuditRepository;

namespace
{

void createSchema(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS app_users ("
          "id TEXT PRIMARY KEY, username TEXT NOT NULL UNIQUE, "
          "password_hash TEXT NOT NULL, control_set TEXT NOT NULL, "
          "is_active INTEGER NOT NULL DEFAULT 1, created_at INTEGER NOT NULL, "
          "updated_at INTEGER NOT NULL, last_login_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_sessions ("
          "id TEXT PRIMARY KEY, user_id TEXT NOT NULL, client_id TEXT NULL, "
          "token_hash TEXT NOT NULL UNIQUE, created_at INTEGER NOT NULL, "
          "expires_at INTEGER NOT NULL, revoked_at INTEGER NULL, "
          "last_used_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_audit_log ("
          "id TEXT PRIMARY KEY, client_id TEXT NULL, username TEXT NULL, "
          "user_id TEXT NULL, action TEXT NOT NULL, result TEXT NOT NULL, "
          "reason TEXT NULL, created_at INTEGER NOT NULL)";
}

struct Env
{
    soci::session db {soci::sqlite3, ":memory:"};
    UserCredentialsRepository users {db};
    AuthSessionRepository sessions {db};
    PasswordHasher hasher;
    TokenGenerator tokenGen;
    AuthAuditLogRepository auth_audit {db};
    AuthBrokerService broker {
        users, sessions, hasher, tokenGen, auth_audit, std::chrono::hours(8)};
    SystemClock clock;
    InMemoryRateLimiter limiter {clock};
    AdminConfig admin;
    InMemoryAdminAuditRepository audit_repo;
    std::shared_ptr<PersistentAuditSink> sink =
        std::make_shared<PersistentAuditSink>(
            audit_repo, url_shortener::observability::Logger("test"));
    std::shared_ptr<AdminAuthService> svc =
        std::make_shared<AdminAuthService>(broker, limiter, 100, 60);

    Env()
    {
        createSchema(db);
        const auto hash = hasher.hashPassword("secret");
        users.createUser("alice", hash, ControlSet::Admin);
        admin.csrf_key =
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        admin.port = 9000;
        admin.bind_address = "127.0.0.1";
        admin.session_idle_seconds = 1800;
        svc->setAuditTrail(sink, "test-salt");
    }

    std::string login()
    {
        const auto created = broker.createSession("alice", "secret");
        BOOST_REQUIRE(created.ok);
        return created.rawToken;
    }

    std::size_t count(const std::string& action)
    {
        AdminAuditQuery q;
        q.action = action;
        AdminAuditPage page;
        std::string err;
        BOOST_REQUIRE(audit_repo.query(q, &page, &err));
        return page.total;
    }
};

bhttp::request<bhttp::string_body> makeReq(bhttp::verb method,
                                           const std::string& target,
                                           const std::string& host)
{
    bhttp::request<bhttp::string_body> req {method, target, 11};
    req.set(bhttp::field::host, host);
    return req;
}

/// @brief A login rate limiter whose Allow always reports a backend error, so
/// the attempt could NOT be recorded (simulating admin_auth.db / limiter
/// contention). Used to exercise the fail-closed login path (close-review
/// R2-L3).
class FailingRateLimiter final : public IRateLimiter
{
public:
    RateLimitDecision Allow(const std::string& /*key*/,
                            std::uint64_t /*limit*/,
                            std::chrono::seconds /*window*/,
                            RateLimitError* error) override
    {
        if (error != nullptr) {
            *error = RateLimitError::unavailable;
        }
        // The decision value is irrelevant once an error is set; return a deny
        // so a fail-open bug (admitting on error) would be caught either way.
        RateLimitDecision decision;
        decision.allowed = false;
        return decision;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(logout_writes_a_logout_row_with_hashed_peer)
{
    Env env;
    const std::string token = env.login();
    env.svc->logout(token, "127.0.0.1", "alice");

    AdminAuditQuery q;
    q.action = "logout";
    AdminAuditPage page;
    std::string err;
    BOOST_REQUIRE(env.audit_repo.query(q, &page, &err));
    BOOST_REQUIRE(page.total == 1U);
    BOOST_TEST(page.items[0].console_user == "alice");
    BOOST_TEST(page.items[0].result == "success");
    // Peer is hashed (HMAC), never the raw IP.
    BOOST_REQUIRE(page.items[0].source_ip_hash.has_value());
    BOOST_TEST(page.items[0].source_ip_hash.value() != "127.0.0.1");
}

BOOST_AUTO_TEST_CASE(unauthenticated_request_writes_permission_denied)
{
    Env env;
    AdminSessionMiddleware mw(env.svc, env.admin);
    mw.setAuditTrail(env.sink, "test-salt");

    const auto peer = boost::asio::ip::make_address("127.0.0.1");
    auto req = makeReq(bhttp::verb::get,
                       "/admin/api/v1/auth/me",
                       "127.0.0.1:9000");  // no cookie -> not_authenticated
    const auto d = mw.authorize(req, peer, false);
    BOOST_TEST(!d.authorized);

    AdminAuditQuery q;
    q.action = "permission_denied";
    AdminAuditPage page;
    std::string err;
    BOOST_REQUIRE(env.audit_repo.query(q, &page, &err));
    BOOST_REQUIRE(page.total == 1U);
    BOOST_TEST(page.items[0].result == "not_authenticated");
    BOOST_REQUIRE(page.items[0].source_ip_hash.has_value());
    BOOST_TEST(page.items[0].source_ip_hash.value() != "127.0.0.1");
}

BOOST_AUTO_TEST_CASE(throttled_logins_write_at_most_one_row)
{
    Env env;
    // A dedicated service with a tight throttle (limit 1 / 60s window).
    SystemClock clock;
    InMemoryRateLimiter limiter {clock};
    AdminAuthService svc {env.broker, limiter, 1, 60};
    svc.setAuditTrail(env.sink, "test-salt");

    // Repeated failed logins from one peer: the first is admitted (and fails
    // creds), the rest are throttled -> at most one login.throttled row.
    for (int i = 0; i < 6; ++i) {
        (void)svc.login("10.0.0.5", "alice", "wrong-password");
    }
    BOOST_TEST(env.count("login.throttled") == 1U);
}

// Close-review R2-L3: when the login throttle cannot record the attempt (a
// backend/limiter error), login must fail CLOSED — refused with `busy` BEFORE
// any credential check, issuing no session — and the outcome must be IDENTICAL
// whether or not the password is correct, so contention can never make brute
// force cheaper (no free uncounted guess, no credential-validity oracle).
BOOST_AUTO_TEST_CASE(login_throttle_backend_error_fails_closed_uniformly)
{
    Env env;
    FailingRateLimiter failing;
    AdminAuthService svc {env.broker, failing, 100, 60};
    svc.setAuditTrail(env.sink, "test-salt");

    // Correct password: still refused busy, no session (credential check never
    // ran — alice/secret would otherwise succeed).
    const auto right = svc.login("10.0.0.7", "alice", "secret");
    BOOST_TEST(right.busy);
    BOOST_TEST(!right.ok);
    BOOST_TEST(!right.rate_limited);
    BOOST_TEST(right.raw_token.empty());
    BOOST_TEST(right.session_id.empty());

    // Wrong password: byte-identical outcome — no oracle.
    const auto wrong = svc.login("10.0.0.7", "alice", "definitely-wrong");
    BOOST_TEST(wrong.busy);
    BOOST_TEST(!wrong.ok);
    BOOST_TEST(!wrong.rate_limited);
    BOOST_TEST(wrong.raw_token.empty());

    // No success audit row was written for either attempt (no session issued).
    BOOST_TEST(env.count("login.success") == 0U);
}

// The in-memory limiter the server actually ships never reports a backend error
// for a valid key/window, so the fail-closed path does not change normal
// logins: a wrong password is still a plain non-ok outcome (not `busy`), and a
// correct one still succeeds.
BOOST_AUTO_TEST_CASE(in_memory_limiter_never_trips_the_busy_path)
{
    Env env;  // env.svc uses an InMemoryRateLimiter
    const auto wrong = env.svc->login("10.0.0.8", "alice", "nope");
    BOOST_TEST(!wrong.busy);
    BOOST_TEST(!wrong.ok);
    const auto ok = env.svc->login("10.0.0.8", "alice", "secret");
    BOOST_TEST(!ok.busy);
    BOOST_TEST(ok.ok);
    BOOST_TEST(!ok.raw_token.empty());
}

BOOST_AUTO_TEST_CASE(denied_rows_are_rate_bounded_per_peer_window)
{
    Env env;
    AdminSessionMiddleware mw(env.svc, env.admin);
    mw.setAuditTrail(env.sink, "test-salt");

    const auto peer = boost::asio::ip::make_address("127.0.0.1");
    auto req =
        makeReq(bhttp::verb::get, "/admin/api/v1/auth/me", "127.0.0.1:9000");
    for (int i = 0; i < 25; ++i) {
        (void)mw.authorize(req, peer, false);
    }
    // At most one permission_denied row for this (peer, reason) in the window.
    BOOST_TEST(env.count("permission_denied") == 1U);
}

// Review item 4: the one shared dedup-key builder falls back to the raw peer
// when the peer hash is empty (empty salt), so the middleware and the auth
// service key the dedup map identically and never collapse every peer onto one
// empty key.
BOOST_AUTO_TEST_CASE(dedup_key_falls_back_to_raw_peer_when_hash_empty)
{
    using url_shortener::admin::boundedAuditDedupKey;
    // Empty hash -> the raw peer segment is used.
    BOOST_TEST(
        boundedAuditDedupKey("denied", "", "1.2.3.4", "not_authenticated")
        == "denied:1.2.3.4:not_authenticated");
    // Non-empty hash -> the hash segment wins over the raw peer.
    BOOST_TEST(boundedAuditDedupKey("denied", "abcd", "1.2.3.4", "csrf_failed")
               == "denied:abcd:csrf_failed");
    // Empty reason omits the trailing segment (the login.throttled shape).
    BOOST_TEST(boundedAuditDedupKey("login.throttled", "", "peerA", "")
               == "login.throttled:peerA");
}

// With hashing disabled (empty salt) the deny flood is STILL bounded per peer
// via the raw-peer fallback key — exactly the empty-hash case review item 4
// asks to cover.
BOOST_AUTO_TEST_CASE(denied_rows_bounded_even_without_salt)
{
    Env env;
    AdminSessionMiddleware mw(env.svc, env.admin);
    mw.setAuditTrail(env.sink, "");  // no salt -> no peer hash, raw-peer key

    const auto peer = boost::asio::ip::make_address("10.0.0.9");
    auto req =
        makeReq(bhttp::verb::get, "/admin/api/v1/auth/me", "127.0.0.1:9000");
    for (int i = 0; i < 20; ++i) {
        (void)mw.authorize(req, peer, false);
    }
    BOOST_TEST(env.count("permission_denied") == 1U);
}
