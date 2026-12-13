#define BOOST_TEST_MODULE admin_session_middleware_test
#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_csrf.hpp"
#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/http/admin_session_middleware.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"

// Test type: unit (middleware over a real in-memory auth stack).
// Scenario: the admin session/CSRF gate (R1, R3, R4, R5, R15).
// Boundaries: anonymous, bad Host (DNS rebinding), idle-expired session,
// mutating request missing/invalid CSRF, wrong content-type.
// On failure first check: AdminSessionMiddleware::authorize ordering and the
// pre-bump introspection (AuthSessionRepository::findByTokenHashNoBump).

namespace bhttp = boost::beast::http;
using url_shortener::admin::AdminAuthDecision;
using url_shortener::admin::AdminAuthService;
using url_shortener::admin::AdminSessionMiddleware;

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
    std::shared_ptr<AdminAuthService> svc =
        std::make_shared<AdminAuthService>(broker, limiter, 100, 60);

    Env()
    {
        createSchema(db);
        const auto hash = hasher.hashPassword("secret");
        users.createUser("alice", hash, ControlSet::User);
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

    std::string sessionIdFor(const std::string& token)
    {
        return svc->introspect(token).session_id;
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

}  // namespace

BOOST_AUTO_TEST_CASE(authenticated_get_is_authorized_with_role)
{
    Env env;
    const std::string token = env.login();
    AdminSessionMiddleware mw(env.svc, env.admin);

    auto req =
        makeReq(bhttp::verb::get, "/admin/api/v1/auth/me", "127.0.0.1:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_TEST(d.authorized);
    BOOST_TEST(d.caller.principal == "alice");
    BOOST_TEST((d.caller.control_set == ControlSet::User));
    BOOST_TEST(d.caller.transport == "admin");
    BOOST_TEST(!d.csrf_token.empty());
}

BOOST_AUTO_TEST_CASE(anonymous_is_not_authenticated)
{
    Env env;
    AdminSessionMiddleware mw(env.svc, env.admin);
    auto req =
        makeReq(bhttp::verb::get, "/admin/api/v1/auth/me", "127.0.0.1:9000");
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_TEST(!d.authorized);
    BOOST_TEST(d.status == 401U);
    BOOST_TEST(d.error_code == "not_authenticated");
}

BOOST_AUTO_TEST_CASE(bad_host_is_refused_dns_rebinding)
{
    Env env;
    const std::string token = env.login();
    AdminSessionMiddleware mw(env.svc, env.admin);
    auto req =
        makeReq(bhttp::verb::get, "/admin/api/v1/auth/me", "evil.example:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_TEST(!d.authorized);
    BOOST_TEST(d.status == 401U);
}

namespace
{
// Sets last_used_at to a fixed epoch so idle can be measured against an
// injected ManualClock deterministically.
void set_last_used(Env& env, const std::string& sid, long long epoch)
{
    env.db << "UPDATE auth_sessions SET last_used_at = :t WHERE id = :id",
        soci::use(epoch), soci::use(sid);
}
void set_created(Env& env, const std::string& sid, long long epoch)
{
    env.db << "UPDATE auth_sessions SET created_at = :t WHERE id = :id",
        soci::use(epoch), soci::use(sid);
}
long long last_used_of(Env& env, const std::string& token)
{
    return env.svc->introspect(token).last_used_at_epoch;
}
std::chrono::system_clock::time_point tp(long long epoch)
{
    return std::chrono::system_clock::time_point(std::chrono::seconds(epoch));
}
}  // namespace

// R1/T-130 with ManualClock: at exactly the idle limit the session is still
// valid (boundary); one second past it, it is rejected.
BOOST_AUTO_TEST_CASE(idle_boundary_is_inclusive_then_expires)
{
    Env env;
    const std::string token = env.login();
    const std::string sid = env.sessionIdFor(token);
    const long long t0 = 1'000'000;
    set_last_used(env, sid, t0);
    env.admin.session_idle_seconds = 1800;

    // Exactly at the limit (delta == window): authorized.
    auto clock_at_limit = std::make_shared<ManualClock>(tp(t0 + 1800));
    AdminSessionMiddleware mw_ok(env.svc, env.admin, clock_at_limit);
    auto req =
        makeReq(bhttp::verb::get, "/admin/api/v1/auth/me", "127.0.0.1:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    BOOST_TEST(mw_ok.authorize(req, std::nullopt, false).authorized);

    // One second past: rejected (re-fetch last_used since the OK bumped it).
    set_last_used(env, sid, t0);
    auto clock_past = std::make_shared<ManualClock>(tp(t0 + 1801));
    AdminSessionMiddleware mw_exp(env.svc, env.admin, clock_past);
    const AdminAuthDecision d = mw_exp.authorize(req, std::nullopt, false);
    BOOST_TEST(!d.authorized);
    BOOST_TEST(d.status == 401U);
    BOOST_TEST(d.error_code == "not_authenticated");
}

// Absolute-expiry with ManualClock: measured from session creation.
BOOST_AUTO_TEST_CASE(absolute_expiry_is_enforced_with_manual_clock)
{
    Env env;
    const std::string token = env.login();
    const std::string sid = env.sessionIdFor(token);
    const long long t0 = 2'000'000;
    set_created(env, sid, t0);
    set_last_used(env, sid, t0 + 28'700);  // recently active (not idle)
    env.admin.session_idle_seconds = 1800;
    env.admin.session_absolute_seconds = 28800;

    // One past the absolute window.
    auto clock = std::make_shared<ManualClock>(tp(t0 + 28'801));
    AdminSessionMiddleware mw(env.svc, env.admin, clock);
    auto req =
        makeReq(bhttp::verb::get, "/admin/api/v1/auth/me", "127.0.0.1:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_TEST(!d.authorized);
    BOOST_TEST(d.status == 401U);
}

// An authorized request bumps last_used_at; a rejected (idle) one does not.
BOOST_AUTO_TEST_CASE(authorized_bumps_last_used_rejected_does_not)
{
    Env env;
    const std::string token = env.login();
    const std::string sid = env.sessionIdFor(token);
    const long long t0 = 1'000'000;
    env.admin.session_idle_seconds = 1800;

    // Authorized: within idle window -> touch() bumps last_used to real now.
    set_last_used(env, sid, t0);
    auto clock_ok = std::make_shared<ManualClock>(tp(t0 + 10));
    AdminSessionMiddleware mw_ok(env.svc, env.admin, clock_ok);
    auto req =
        makeReq(bhttp::verb::get, "/admin/api/v1/auth/me", "127.0.0.1:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    BOOST_REQUIRE(mw_ok.authorize(req, std::nullopt, false).authorized);
    BOOST_TEST(last_used_of(env, token) != t0);  // bumped

    // Rejected (idle): last_used must stay at the backdated value.
    set_last_used(env, sid, t0);
    auto clock_exp = std::make_shared<ManualClock>(tp(t0 + 5000));
    AdminSessionMiddleware mw_exp(env.svc, env.admin, clock_exp);
    BOOST_REQUIRE(!mw_exp.authorize(req, std::nullopt, false).authorized);
    BOOST_TEST(last_used_of(env, token) == t0);  // not bumped
}

BOOST_AUTO_TEST_CASE(mutating_without_csrf_is_csrf_failed)
{
    Env env;
    const std::string token = env.login();
    AdminSessionMiddleware mw(env.svc, env.admin);
    auto req = makeReq(
        bhttp::verb::post, "/admin/api/v1/auth/logout", "127.0.0.1:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    req.set(bhttp::field::content_type, "application/json");
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_TEST(!d.authorized);
    BOOST_TEST(d.status == 403U);
    BOOST_TEST(d.error_code == "csrf_failed");
}

BOOST_AUTO_TEST_CASE(mutating_with_valid_csrf_is_authorized)
{
    Env env;
    const std::string token = env.login();
    const std::string sid = env.sessionIdFor(token);
    const std::string csrf = url_shortener::admin::deriveCsrfToken(k_key, sid);
    AdminSessionMiddleware mw(env.svc, env.admin);
    auto req = makeReq(
        bhttp::verb::post, "/admin/api/v1/auth/logout", "127.0.0.1:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    req.set(bhttp::field::content_type, "application/json");
    req.set("X-CSRF-Token", csrf);
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_TEST(d.authorized);
    BOOST_TEST(d.raw_token == token);
}

BOOST_AUTO_TEST_CASE(mutating_wrong_content_type_is_rejected)
{
    Env env;
    const std::string token = env.login();
    AdminSessionMiddleware mw(env.svc, env.admin);
    auto req = makeReq(
        bhttp::verb::post, "/admin/api/v1/auth/logout", "127.0.0.1:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    req.set(bhttp::field::content_type, "text/plain");
    const AdminAuthDecision d = mw.authorize(req, std::nullopt, false);
    BOOST_TEST(!d.authorized);
    BOOST_TEST(d.status == 415U);
}

// Spec-named scenario: POST /admin/api/v1/auth/login is EXEMPT from the session
// gate — an anonymous (cookie-less) login with valid credentials succeeds,
// while an anonymous /auth/me is gated to 401. Exercised through the router,
// which is the component that applies the exemption.
BOOST_AUTO_TEST_CASE(login_is_exempt_from_session_gate)
{
    Env env;
    ServerConfig config;
    config.admin = env.admin;
    url_shortener::app::LinkBackendHandle backend;
    url_shortener::composition::CommandRuntimeOptions opts;
    opts.admin = url_shortener::admin::AdminRuntimeServices {&env.broker};
    auto runtime = std::make_shared<url_shortener::composition::CommandRuntime>(
        url_shortener::composition::build_command_runtime(config, backend, opts));
    url_shortener::admin::AdminRouter router =
        url_shortener::admin::AdminRouterBuilder::buildAdminRouter(
            env.svc, url_shortener::composition::shareRegistry(runtime), env.admin);

    // Anonymous login with valid creds -> 200 (not gated).
    bhttp::request<bhttp::string_body> login {
        bhttp::verb::post, "/admin/api/v1/auth/login", 11};
    login.set(bhttp::field::host, "127.0.0.1:9000");
    login.set(bhttp::field::content_type, "application/json");
    login.body() = "{\"username\":\"alice\",\"password\":\"secret\"}";
    login.prepare_payload();
    BOOST_TEST(router.dispatch(login, config, false, std::nullopt).result_int()
               == 200);

    // Anonymous /auth/me -> 401 (gated).
    bhttp::request<bhttp::string_body> me {
        bhttp::verb::get, "/admin/api/v1/auth/me", 11};
    me.set(bhttp::field::host, "127.0.0.1:9000");
    BOOST_TEST(router.dispatch(me, config, false, std::nullopt).result_int()
               == 401);
}
