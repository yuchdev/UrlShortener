#define BOOST_TEST_MODULE csrf_denied_audit_user_test
#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_csrf.hpp"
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
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: unit (admin session middleware deny auditing; Task 07.0 subtask
//   05, observation (a)).
// Scenario: a mutating request refused for a bad/missing CSRF token by a VALID
//   session must be audited with the session's username, not an empty
//   console_user; a pre-session denial (no cookie) has no trustworthy user and
//   stays empty.
// Boundaries: valid session + bad CSRF (403); anonymous no-cookie (401).
// On failure first check: the emit_denied/deny console_user plumbing in
//   admin_session_middleware.cpp.

namespace bhttp = boost::beast::http;
using url_shortener::admin::AdminAuthDecision;
using url_shortener::admin::AdminAuthService;
using url_shortener::admin::AdminSessionMiddleware;
using url_shortener::admin::PersistentAuditSink;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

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
    AuthAuditLogRepository audit {db};
    AuthBrokerService broker {
        users, sessions, hasher, tokenGen, audit, std::chrono::hours(8)};
    SystemClock clock;
    InMemoryRateLimiter limiter {clock};
    AdminConfig admin;
    url_shortener::storage::inmemory::InMemoryAdminAuditRepository auditRepo;
    std::shared_ptr<PersistentAuditSink> sink =
        std::make_shared<PersistentAuditSink>(
            auditRepo, url_shortener::observability::Logger("admin_audit_test"));
    std::shared_ptr<AdminAuthService> svc =
        std::make_shared<AdminAuthService>(broker, limiter, 0, 60);

    Env()
    {
        createSchema(db);
        users.createUser(
            "alice", hasher.hashPassword("secret"), ControlSet::Admin);
        admin.csrf_key = k_key;
        admin.port = 9000;
        admin.bind_address = "127.0.0.1";
        admin.session_idle_seconds = 1800;
    }

    std::string login()
    {
        const auto created = broker.createSession("alice", "secret");
        BOOST_REQUIRE(created.ok);
        return created.rawToken;
    }
};

bhttp::request<bhttp::string_body> mutatingReq()
{
    bhttp::request<bhttp::string_body> req {
        bhttp::verb::post, "/admin/api/v1/auth/logout", 11};
    req.set(bhttp::field::host, "127.0.0.1:9000");
    req.set(bhttp::field::content_type, "application/json");
    return req;
}

}  // namespace

// A valid session refused for a bad CSRF token is audited naming the session's
// user (observation (a) fix).
BOOST_AUTO_TEST_CASE(csrf_denied_valid_session_names_the_user)
{
    Env env;
    AdminSessionMiddleware mw(env.svc, env.admin);
    mw.setAuditTrail(env.sink, "deny-salt-test");
    const std::string token = env.login();

    auto req = mutatingReq();
    req.set(bhttp::field::cookie, "admin_session=" + token);
    // No X-CSRF-Token header -> csrf_failed.
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_REQUIRE(!d.authorized);
    BOOST_REQUIRE(d.status == 403U);

    url_shortener::storage::AdminAuditQuery q;
    q.action = "permission_denied";
    url_shortener::storage::AdminAuditPage page;
    std::string error;
    BOOST_REQUIRE(env.auditRepo.query(q, &page, &error));
    BOOST_REQUIRE(page.items.size() == 1U);
    BOOST_TEST(page.items[0].result == "csrf_failed");
    BOOST_TEST(page.items[0].console_user == "alice");
}

// A pre-session denial (no cookie) has no trustworthy user: console_user stays
// empty (the fix must not fabricate a username where none was authenticated).
BOOST_AUTO_TEST_CASE(anonymous_denial_has_empty_console_user)
{
    Env env;
    AdminSessionMiddleware mw(env.svc, env.admin);
    mw.setAuditTrail(env.sink, "deny-salt-test");

    auto req = mutatingReq();  // no cookie at all
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_REQUIRE(!d.authorized);
    BOOST_REQUIRE(d.status == 401U);

    url_shortener::storage::AdminAuditQuery q;
    q.action = "permission_denied";
    url_shortener::storage::AdminAuditPage page;
    std::string error;
    BOOST_REQUIRE(env.auditRepo.query(q, &page, &error));
    BOOST_REQUIRE(page.items.size() == 1U);
    BOOST_TEST(page.items[0].result == "not_authenticated");
    BOOST_TEST(page.items[0].console_user.empty());
}

namespace
{

std::size_t deniedRowCount(Env& env)
{
    url_shortener::storage::AdminAuditQuery q;
    q.action = "permission_denied";
    url_shortener::storage::AdminAuditPage page;
    std::string error;
    BOOST_REQUIRE(env.auditRepo.query(q, &page, &error));
    return page.items.size();
}

}  // namespace

// D2: two DIFFERENT users refused for a bad CSRF token in the same window on
// the shared loopback peer must produce TWO permission_denied rows. Before the
// fix the per-(peer, reason) key collapsed both onto one row, so user A's
// refusal silently suppressed user B's; the key now carries the session user.
BOOST_AUTO_TEST_CASE(two_users_refused_in_one_window_write_two_rows)
{
    Env env;
    env.users.createUser(
        "bob", env.hasher.hashPassword("secret"), ControlSet::Admin);
    env.admin.login_rate_window_seconds = 3600;  // stable dedup window
    AdminSessionMiddleware mw(env.svc, env.admin);
    mw.setAuditTrail(env.sink, "deny-salt-test");

    const auto alice = env.broker.createSession("alice", "secret");
    const auto bob = env.broker.createSession("bob", "secret");
    BOOST_REQUIRE(alice.ok);
    BOOST_REQUIRE(bob.ok);

    auto ra = mutatingReq();  // no X-CSRF-Token -> csrf_failed
    ra.set(bhttp::field::cookie, "admin_session=" + alice.rawToken);
    auto rb = mutatingReq();
    rb.set(bhttp::field::cookie, "admin_session=" + bob.rawToken);
    BOOST_REQUIRE(!mw.authorize(ra, std::nullopt, false).authorized);
    BOOST_REQUIRE(!mw.authorize(rb, std::nullopt, false).authorized);

    BOOST_TEST(deniedRowCount(env) == 2U);
}

// D2: the same user refused many times in one window still collapses to ONE row
// (the bound is preserved per (peer, user, reason) per window).
BOOST_AUTO_TEST_CASE(one_user_refused_many_times_writes_one_row)
{
    Env env;
    env.admin.login_rate_window_seconds = 3600;  // stable dedup window
    AdminSessionMiddleware mw(env.svc, env.admin);
    mw.setAuditTrail(env.sink, "deny-salt-test");

    const auto alice = env.broker.createSession("alice", "secret");
    BOOST_REQUIRE(alice.ok);

    for (int i = 0; i < 50; ++i) {
        auto r = mutatingReq();  // no X-CSRF-Token -> csrf_failed
        r.set(bhttp::field::cookie, "admin_session=" + alice.rawToken);
        BOOST_REQUIRE(!mw.authorize(r, std::nullopt, false).authorized);
    }

    BOOST_TEST(deniedRowCount(env) == 1U);
}
