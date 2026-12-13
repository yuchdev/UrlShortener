#define BOOST_TEST_MODULE admin_auth_flow_test
#include <chrono>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_csrf.hpp"
#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"

// Test type: integration (admin router over the full auth stack + command
// registry).
// Scenario: the gaps around the HTTP auth flow not covered by
// 01_admin_auth_api_test - login never trusts an incoming cookie and rotates
// the token (R6/T-134), the common error envelope + X-Request-Id on an admin
// error (C4), the admin security-header set on SUCCESS responses (R11), the
// exact per-role permissions[] UI hints (ADR 0004 §5), and a disabled user's
// live session refused on the next request (R2/T-131).
// On failure first check: AdminRouter::dispatch wiring, AdminAuthEndpoints and
// AdminSessionMiddleware, and permissionsForRole in admin_auth_service.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

// The exact, order-stable permissions[] arrays rendered for each role
// (ADR 0004 §5; admin extends the read-only set with the three write/manage
// hints). Asserted as a single substring so a reordering or a dropped/added
// permission fails loudly.
// ADR 0004 §5 (amended 2026-12-03): the read-only set is exactly the `read`-
// permission UI hints; the identity overlays (visitor_profiles/fingerprints/ips
// :read), url_pairs:write, exports:create_raw, console_users:manage and the now
// Admin-only audit_log:read (Task 07.0, T-192) are Admin-only.
const std::string k_read_only_perms =
    "\"permissions\":[\"analytics:read\",\"url_pairs:read\","
    "\"settings:read\",\"exports:create_aggregate\"]";
const std::string k_admin_perms =
    "\"permissions\":[\"analytics:read\",\"url_pairs:read\","
    "\"settings:read\",\"exports:create_aggregate\","
    "\"url_pairs:write\",\"visitor_profiles:read\",\"fingerprints:read\","
    "\"ips:read\",\"exports:create_raw\",\"console_users:manage\","
    "\"audit_log:read\"]";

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
    std::shared_ptr<admin::AdminAuthService> svc =
        std::make_shared<admin::AdminAuthService>(broker, limiter, 100, 60);
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";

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

    static bhttp::request<bhttp::string_body> req(
        bhttp::verb method,
        const std::string& target,
        const std::string& host = "127.0.0.1:9000")
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, host);
        return r;
    }

    bhttp::response<bhttp::string_body> login(const std::string& user,
                                              const std::string& pw,
                                              const std::string& cookie = {})
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        if (!cookie.empty()) {
            r.set(bhttp::field::cookie, cookie);
        }
        r.body() =
            "{\"username\":\"" + user + "\",\"password\":\"" + pw + "\"}";
        r.prepare_payload();
        return dispatch(r);
    }
};

// Extracts the admin_session cookie value from a Set-Cookie header.
std::string cookie_token(const bhttp::response<bhttp::string_body>& res)
{
    const auto header = res[bhttp::field::set_cookie];
    const std::string s(header.data(), header.size());
    const std::string key = "admin_session=";
    const auto pos = s.find(key);
    if (pos == std::string::npos) {
        return {};
    }
    const auto start = pos + key.size();
    const auto end = s.find(';', start);
    return s.substr(start, end - start);
}

bool has_admin_security_headers(const bhttp::response<bhttp::string_body>& r)
{
    return r["X-Content-Type-Options"] == "nosniff"
        && r["X-Frame-Options"] == "DENY"
        && r["Referrer-Policy"] == "no-referrer"
        && r[bhttp::field::cache_control] == "no-store";
}

}  // namespace

// R6/T-134: login never reads an incoming admin_session cookie; it always mints
// a fresh session and overwrites the cookie. Two logins yield distinct tokens,
// and a login carrying a stale/garbage cookie still succeeds with a new token.
BOOST_AUTO_TEST_CASE(login_ignores_incoming_cookie_and_rotates_token)
{
    Harness h;
    const auto first = h.login("admin", "secret");
    BOOST_REQUIRE(first.result_int() == 200);
    const std::string token1 = cookie_token(first);
    BOOST_REQUIRE(!token1.empty());

    // A second login that presents the first session's cookie must not reuse
    // it.
    const auto second = h.login("admin", "secret", "admin_session=" + token1);
    BOOST_REQUIRE(second.result_int() == 200);
    const std::string token2 = cookie_token(second);
    BOOST_REQUIRE(!token2.empty());
    BOOST_TEST(token1 != token2);

    // A login carrying a garbage cookie still mints a usable session.
    const auto third =
        h.login("admin", "secret", "admin_session=not-a-real-token");
    BOOST_REQUIRE(third.result_int() == 200);
    const std::string token3 = cookie_token(third);
    BOOST_TEST(!token3.empty());
    BOOST_TEST(token3 != token1);
    BOOST_TEST(token3 != token2);

    // The freshly minted token authenticates.
    auto me = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me.set(bhttp::field::cookie, "admin_session=" + token3);
    BOOST_TEST(h.dispatch(me).result_int() == 200);
}

// C4: an admin error response uses the common envelope
// {"error":{"code","message","request_id"}} and propagates the resolved request
// id into the X-Request-Id header. The admin session wrapper stamps
// X-Internal-Request-Id before dispatch; emulate that here and assert both the
// body field and the header carry it.
BOOST_AUTO_TEST_CASE(admin_error_uses_common_envelope_with_request_id)
{
    Harness h;
    const std::string rid = "req_flow_test_0001";
    auto me = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me.set("X-Internal-Request-Id", rid);
    const auto res = h.dispatch(me);

    BOOST_TEST(res.result_int() == 401);
    const std::string& body = res.body();
    BOOST_TEST(body.find("\"error\"") != std::string::npos);
    BOOST_TEST(body.find("\"code\":\"not_authenticated\"")
               != std::string::npos);
    BOOST_TEST(body.find("\"message\"") != std::string::npos);
    BOOST_TEST(body.find("\"request_id\":\"" + rid + "\"")
               != std::string::npos);
    BOOST_TEST(res["X-Request-Id"] == rid);
}

// R11: the admin security-header set is present on SUCCESS responses (login 200
// and auth.me 200), not only on errors (01_admin_auth_api_test covers errors).
BOOST_AUTO_TEST_CASE(success_responses_carry_admin_security_headers)
{
    Harness h;
    const auto login = h.login("admin", "secret");
    BOOST_REQUIRE(login.result_int() == 200);
    BOOST_TEST(has_admin_security_headers(login));

    auto me = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me.set(bhttp::field::cookie, "admin_session=" + cookie_token(login));
    const auto me_res = h.dispatch(me);
    BOOST_REQUIRE(me_res.result_int() == 200);
    BOOST_TEST(has_admin_security_headers(me_res));
}

// ADR 0004 §5: auth.me renders the EXACT per-role permissions[] UI hint set.
BOOST_AUTO_TEST_CASE(auth_me_permissions_are_exact_for_admin)
{
    Harness h;
    const auto login = h.login("admin", "secret");
    auto me = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me.set(bhttp::field::cookie, "admin_session=" + cookie_token(login));
    const auto res = h.dispatch(me);
    BOOST_REQUIRE(res.result_int() == 200);
    BOOST_TEST(res.body().find("\"role\":\"admin\"") != std::string::npos);
    BOOST_TEST(res.body().find(k_admin_perms) != std::string::npos);
}

BOOST_AUTO_TEST_CASE(auth_me_permissions_are_exact_for_read_only)
{
    Harness h;
    h.users.createUser("viewer", h.hasher.hashPassword("pw"), ControlSet::User);
    const auto login = h.login("viewer", "pw");
    auto me = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me.set(bhttp::field::cookie, "admin_session=" + cookie_token(login));
    const auto res = h.dispatch(me);
    BOOST_REQUIRE(res.result_int() == 200);
    BOOST_TEST(res.body().find("\"role\":\"read-only\"") != std::string::npos);
    BOOST_TEST(res.body().find(k_read_only_perms) != std::string::npos);
    // The read-only array must NOT carry any admin-only hint (incl. the now
    // Admin-only audit_log:read and the identity overlays, Task 07.0 / ADR §5
    // amended 2026-12-03).
    BOOST_TEST(res.body().find("console_users:manage") == std::string::npos);
    BOOST_TEST(res.body().find("url_pairs:write") == std::string::npos);
    BOOST_TEST(res.body().find("exports:create_raw") == std::string::npos);
    BOOST_TEST(res.body().find("audit_log:read") == std::string::npos);
    BOOST_TEST(res.body().find("visitor_profiles:read") == std::string::npos);
    BOOST_TEST(res.body().find("fingerprints:read") == std::string::npos);
    BOOST_TEST(res.body().find("ips:read") == std::string::npos);
}

// R2/T-131: disabling a user kills their live admin session - the very next
// request on the still-held cookie is refused 401, without a logout.
BOOST_AUTO_TEST_CASE(disabled_user_live_session_refused_on_next_request)
{
    Harness h;
    h.users.createUser("victim", h.hasher.hashPassword("pw"), ControlSet::User);
    const auto login = h.login("victim", "pw");
    BOOST_REQUIRE(login.result_int() == 200);
    const std::string token = cookie_token(login);

    // Session works before the disable.
    auto before = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    before.set(bhttp::field::cookie, "admin_session=" + token);
    BOOST_REQUIRE(h.dispatch(before).result_int() == 200);

    // Disable the user; introspection must now reject the live session.
    h.users.deactivateUser("victim");

    auto after = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    after.set(bhttp::field::cookie, "admin_session=" + token);
    const auto res = h.dispatch(after);
    BOOST_TEST(res.result_int() == 401);
    BOOST_TEST(res.body().find("not_authenticated") != std::string::npos);
}
