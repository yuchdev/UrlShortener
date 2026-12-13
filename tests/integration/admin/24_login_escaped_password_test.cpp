#define BOOST_TEST_MODULE login_escaped_password_test
#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/json_scan.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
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

// Test type: integration (admin login over the full auth stack + real router,
//   Task 07.0 subtask 05, Defect 1).
// Scenario: a console user whose password contains a JSON-escaped character
//   (tab, newline, U+0001, an escape of an ordinary char, quote, backslash,
//   non-ASCII, a surrogate pair) must be able to log in with the identical JSON
//   body - the login endpoint decodes escapes the same way user.create does. A
//   hostile escaped failed-login username must be audited as sanitised/bounded
//   text, not the raw escape bytes.
// Boundaries: each escape class; the hostile `a\u0000c\nd` username row.
// On failure first check: admin::decodeLoginStringField in
//   admin_auth_endpoints.cpp and the sanitize in admin_audit_sanitize.hpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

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

struct Harness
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
    ServerConfig config;
    app::LinkBackendHandle backend;
    storage::inmemory::InMemoryAdminAuditRepository auditRepo;
    std::shared_ptr<admin::PersistentAuditSink> sink =
        std::make_shared<admin::PersistentAuditSink>(
            auditRepo, observability::Logger("admin_audit_test"));
    std::shared_ptr<admin::AdminAuthService> svc =
        std::make_shared<admin::AdminAuthService>(broker, limiter, 0, 60);
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        // Record transport auth events (login.failure) into the trail; a
        // non-empty salt is used only for the peer hash, never the password.
        svc->setAuditTrail(sink, "login-salt-test");

        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc, composition::shareRegistry(runtime), config.admin));
    }

    bhttp::response<bhttp::string_body> dispatch(
        bhttp::request<bhttp::string_body>& req)
    {
        return router->dispatch(req, config, false, std::nullopt);
    }

    // Logs in with an exact, caller-supplied JSON body so the test controls the
    // on-the-wire escape bytes.
    bhttp::response<bhttp::string_body> loginRaw(const std::string& body)
    {
        bhttp::request<bhttp::string_body> r {
            bhttp::verb::post, "/admin/api/v1/auth/login", 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = body;
        r.prepare_payload();
        return dispatch(r);
    }
};

}  // namespace

// A password containing any JSON escape class can be created (decoded plaintext
// hashed) and then logged in with the identical escaped body: byte-for-byte
// round-trip through decode -> hash -> verify.
BOOST_AUTO_TEST_CASE(escaped_passwords_round_trip_create_then_login)
{
    struct Case
    {
        const char* name;
        std::string user;
        std::string escaped;  // bytes between the JSON quotes in the body
    };
    const std::vector<Case> cases = {
        {"tab", "utab", "aaaaaaaaaaaa\\t"},
        {"newline", "unl", "aaaaaaaaaaaa\\n"},
        {"u0001", "uctl", "aaaaaaaaaaaa\\u0001"},
        {"escape_ordinary", "uord", "aaaaaaaaaaaa\\u0041"},
        {"quote", "uquote", "aaaaaaaaaaaa\\\""},
        {"backslash", "ubs", "aaaaaaaaaaaa\\\\"},
        {"non_ascii", "uacc", "aaaaaaaaaaaa\\u00e9"},
        {"surrogate", "uemoji", "aaaaaaaaaaaa\\ud83d\\ude00"}};

    for (const Case& c : cases) {
        Harness h;
        // Decode the escaped token the way the command layer (user.create)
        // would, then create the user with exactly that plaintext.
        const std::optional<std::string> plaintext =
            commands::decode_json_string("\"" + c.escaped + "\"");
        BOOST_TEST_REQUIRE(plaintext.has_value(), c.name);
        h.users.createUser(
            c.user, h.hasher.hashPassword(*plaintext), ControlSet::Admin);

        const std::string body = "{\"username\":\"" + c.user
            + "\",\"password\":\"" + c.escaped + "\"}";
        const auto res = h.loginRaw(body);
        BOOST_TEST(res.result_int() == 200, c.name);
    }
}

// A hostile escaped failed-login username decodes, flows to the audit trail,
// and is stored sanitised/bounded (control bytes stripped), never the raw
// escape.
BOOST_AUTO_TEST_CASE(hostile_escaped_username_audited_as_sanitised_text)
{
    Harness h;
    // Unknown user; the login fails (401) but the attempt is audited.
    const std::string body =
        "{\"username\":\"a\\u0000c\\nd\",\"password\":\"whatever12345\"}";
    const auto res = h.loginRaw(body);
    BOOST_TEST(res.result_int() == 401);

    storage::AdminAuditQuery q;
    q.action = "login.failure";
    storage::AdminAuditPage page;
    std::string error;
    BOOST_REQUIRE(h.auditRepo.query(q, &page, &error));
    BOOST_REQUIRE(page.items.size() == 1U);
    // Decoded `a NUL c LF d` -> control bytes stripped -> `acd`.
    BOOST_TEST(page.items[0].console_user == "acd");
    BOOST_TEST(page.items[0].console_user != "au0000cnd");
}
