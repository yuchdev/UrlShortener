#define BOOST_TEST_MODULE admin_auth_api_test
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

#include <boost/test/unit_test.hpp>

#if defined(__unix__) || defined(__APPLE__)
#    include <unistd.h>
#endif

#include <boost/beast/http.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_auth_endpoints.hpp"
#include "url_shortener/admin/http/admin_csrf.hpp"
#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/http/admin_session_middleware.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/json_scan.hpp"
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
// Scenario: login success/failure, authenticated vs anonymous auth.me, logout,
// CSRF-required logout, and the DNS-rebinding Host refusal (R3, R4, R6, R13).
// On failure first check: AdminRouterBuilder wiring and auth.me registration in
// build_command_runtime (CommandRuntimeOptions::admin).

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

// Counts verifyPassword calls so a throttle test can assert the 429 path never
// reaches credential verification (R8).
struct CountingHasher : PasswordHasher
{
    mutable int verify_calls = 0;
    bool verifyPassword(const std::string& password,
                        const std::string& passwordHash) const override
    {
        ++verify_calls;
        return PasswordHasher::verifyPassword(password, passwordHash);
    }
};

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

}  // namespace

BOOST_AUTO_TEST_CASE(login_success_sets_cookie_and_returns_identity)
{
    Harness h;
    auto req = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    req.set(bhttp::field::content_type, "application/json");
    req.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
    req.prepare_payload();

    const auto res = h.dispatch(req);
    BOOST_TEST(res.result_int() == 200);
    const std::string token = cookie_token(res);
    BOOST_TEST(!token.empty());
    // The raw token must NEVER appear in the body (ADR 0004 §2).
    BOOST_TEST(res.body().find(token) == std::string::npos);
    const auto set_cookie = res[bhttp::field::set_cookie];
    const std::string sc(set_cookie.data(), set_cookie.size());
    BOOST_TEST(sc.find("HttpOnly") != std::string::npos);
    BOOST_TEST(sc.find("SameSite=Strict") != std::string::npos);
    BOOST_TEST(sc.find("Path=/admin") != std::string::npos);
    // Plain HTTP (is_tls == false): Secure omitted (R7).
    BOOST_TEST(sc.find("Secure") == std::string::npos);
    BOOST_TEST(res.body().find("csrf_token") != std::string::npos);
    BOOST_TEST(res.body().find("\"role\":\"admin\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(login_failure_is_not_authenticated)
{
    Harness h;
    auto req = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    req.set(bhttp::field::content_type, "application/json");
    req.body() = "{\"username\":\"admin\",\"password\":\"wrong\"}";
    req.prepare_payload();
    const auto res = h.dispatch(req);
    BOOST_TEST(res.result_int() == 401);
    BOOST_TEST(res[bhttp::field::set_cookie].empty());
}

// ADR 0004 §2 "Login errors": a credential failure carries the fixed message
// "invalid credentials", and unknown-user / inactive-user / wrong-password all
// produce BYTE-IDENTICAL bodies (apart from request_id, pinned here via a fixed
// X-Internal-Request-Id), so the endpoint is no credential-enumeration oracle.
BOOST_AUTO_TEST_CASE(
    credential_failures_are_indistinguishable_invalid_credentials)
{
    Harness h;
    h.users.createUser("frozen", h.hasher.hashPassword("pw"), ControlSet::User);
    h.db << "UPDATE app_users SET is_active = 0 WHERE username = 'frozen'";

    const auto body_for = [&](const std::string& user, const std::string& pass)
    {
        auto req = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
        req.set(bhttp::field::content_type, "application/json");
        req.set("X-Internal-Request-Id", "fixed-req-id");
        req.body() =
            "{\"username\":\"" + user + "\",\"password\":\"" + pass + "\"}";
        req.prepare_payload();
        return h.dispatch(req);
    };

    const auto unknown = body_for("ghost", "whatever");  // unknown user
    const auto inactive = body_for("frozen", "pw");  // disabled user
    const auto wrong_pw = body_for("admin", "nope");  // wrong password

    BOOST_TEST(unknown.result_int() == 401);
    BOOST_TEST(inactive.result_int() == 401);
    BOOST_TEST(wrong_pw.result_int() == 401);
    BOOST_TEST(unknown.body().find("invalid credentials") != std::string::npos);
    // Byte-identical bodies: none reveals which credential dimension failed.
    BOOST_TEST(unknown.body() == inactive.body());
    BOOST_TEST(unknown.body() == wrong_pw.body());
}

// ADR 0004 §2 / review item: auth.me augments the command result with
// csrf_token brace-aware. injectCsrfToken must not corrupt a result that holds
// a nested object and a string value containing `}`.
BOOST_AUTO_TEST_CASE(inject_csrf_token_is_brace_aware)
{
    namespace cmd = url_shortener::commands;
    const std::string result =
        "{\"username\":\"a}b\",\"nested\":{\"k\":\"v}\"},\"role\":\"admin\"}";
    const auto out = admin::injectCsrfToken(result, "deadbeef");
    BOOST_REQUIRE(out.has_value());

    const cmd::scan_result scan = cmd::scan_object(*out);
    BOOST_REQUIRE(scan.ok);
    const cmd::json_member* csrf = cmd::find_member(scan.members, "csrf_token");
    BOOST_REQUIRE(csrf != nullptr);
    BOOST_TEST(csrf->raw == "\"deadbeef\"");

    // The nested object and the brace-bearing string survived intact and stayed
    // at top level (the `}` inside them never terminated the object early).
    const cmd::json_member* nested = cmd::find_member(scan.members, "nested");
    BOOST_REQUIRE(nested != nullptr);
    BOOST_TEST((nested->kind == cmd::json_kind::object));
    const cmd::json_member* uname = cmd::find_member(scan.members, "username");
    BOOST_REQUIRE(uname != nullptr);
    BOOST_TEST(cmd::decode_json_string(uname->raw).value() == "a}b");

    // A non-object result yields nullopt so the caller can fall back.
    BOOST_TEST(!admin::injectCsrfToken("not json", "x").has_value());
}

// 01.0 review leftover: a result that ALREADY carries a csrf_token must end up
// with exactly ONE csrf_token member, carrying the transport-authoritative
// value (the pre-existing one is dropped, defence in depth).
BOOST_AUTO_TEST_CASE(inject_csrf_token_replaces_existing_key)
{
    namespace cmd = url_shortener::commands;
    const std::string result =
        "{\"username\":\"a\",\"csrf_token\":\"stale\",\"role\":\"admin\"}";
    const auto out = admin::injectCsrfToken(result, "fresh");
    BOOST_REQUIRE(out.has_value());

    const cmd::scan_result scan = cmd::scan_object(*out);
    BOOST_REQUIRE(scan.ok);
    const cmd::json_member* csrf = cmd::find_member(scan.members, "csrf_token");
    BOOST_REQUIRE(csrf != nullptr);
    BOOST_TEST(csrf->raw == "\"fresh\"");

    // Exactly one csrf_token member survives (scan_object rejects duplicate
    // top-level keys, so a well-formed scan already proves uniqueness; also
    // count raw occurrences as belt-and-braces).
    std::size_t count = 0;
    std::size_t pos = out->find("\"csrf_token\"");
    while (pos != std::string::npos) {
        ++count;
        pos = out->find("\"csrf_token\"", pos + 1);
    }
    BOOST_TEST(count == 1U);
    // The original non-secret members are preserved.
    BOOST_TEST(cmd::find_member(scan.members, "username") != nullptr);
    BOOST_TEST(cmd::find_member(scan.members, "role") != nullptr);
}

// 01.0 review leftover: an empty object result yields exactly
// {"csrf_token":"..."} (the one appended member, nothing else).
BOOST_AUTO_TEST_CASE(inject_csrf_token_into_empty_object)
{
    namespace cmd = url_shortener::commands;
    const auto out = admin::injectCsrfToken("{}", "deadbeef");
    BOOST_REQUIRE(out.has_value());
    BOOST_TEST(*out == "{\"csrf_token\":\"deadbeef\"}");

    const cmd::scan_result scan = cmd::scan_object(*out);
    BOOST_REQUIRE(scan.ok);
    BOOST_TEST(scan.members.size() == 1U);
    const cmd::json_member* csrf = cmd::find_member(scan.members, "csrf_token");
    BOOST_REQUIRE(csrf != nullptr);
    BOOST_TEST(csrf->raw == "\"deadbeef\"");
}

BOOST_AUTO_TEST_CASE(me_anonymous_is_401)
{
    Harness h;
    auto req = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    const auto res = h.dispatch(req);
    BOOST_TEST(res.result_int() == 401);
}

BOOST_AUTO_TEST_CASE(me_authenticated_returns_identity_and_csrf)
{
    Harness h;
    auto login = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    login.set(bhttp::field::content_type, "application/json");
    login.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
    login.prepare_payload();
    const auto login_res = h.dispatch(login);
    const std::string token = cookie_token(login_res);

    auto req = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    const auto res = h.dispatch(req);
    BOOST_TEST(res.result_int() == 200);
    BOOST_TEST(res.body().find("\"username\":\"admin\"") != std::string::npos);
    BOOST_TEST(res.body().find("csrf_token") != std::string::npos);
    BOOST_TEST(res.body().find("console_users:manage") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(logout_requires_csrf)
{
    Harness h;
    auto login = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    login.set(bhttp::field::content_type, "application/json");
    login.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
    login.prepare_payload();
    const std::string token = cookie_token(h.dispatch(login));

    // Without X-CSRF-Token -> 403 csrf_failed.
    auto no_csrf = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/logout");
    no_csrf.set(bhttp::field::cookie, "admin_session=" + token);
    no_csrf.set(bhttp::field::content_type, "application/json");
    BOOST_TEST(h.dispatch(no_csrf).result_int() == 403);

    // With a valid CSRF token -> 204 and the cookie is cleared.
    const std::string sid = h.svc->introspect(token).session_id;
    const std::string csrf = admin::deriveCsrfToken(k_key, sid);
    auto ok = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/logout");
    ok.set(bhttp::field::cookie, "admin_session=" + token);
    ok.set(bhttp::field::content_type, "application/json");
    ok.set("X-CSRF-Token", csrf);
    const auto res = h.dispatch(ok);
    BOOST_TEST(res.result_int() == 204);
    const auto sc = res[bhttp::field::set_cookie];
    BOOST_TEST(std::string(sc.data(), sc.size()).find("Max-Age=0")
               != std::string::npos);

    // After logout the session is revoked -> me is 401.
    auto me = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me.set(bhttp::field::cookie, "admin_session=" + token);
    BOOST_TEST(h.dispatch(me).result_int() == 401);
}

BOOST_AUTO_TEST_CASE(dns_rebinding_host_is_refused)
{
    Harness h;
    auto login = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    login.set(bhttp::field::content_type, "application/json");
    login.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
    login.prepare_payload();
    const std::string token = cookie_token(h.dispatch(login));

    auto req = Harness::req(
        bhttp::verb::get, "/admin/api/v1/auth/me", "evil.example:9000");
    req.set(bhttp::field::cookie, "admin_session=" + token);
    BOOST_TEST(h.dispatch(req).result_int() == 401);
}

BOOST_AUTO_TEST_CASE(unimplemented_admin_command_route_is_404_when_authed)
{
    Harness h;
    auto login = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    login.set(bhttp::field::content_type, "application/json");
    login.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
    login.prepare_payload();
    const std::string token = cookie_token(h.dispatch(login));

    // Authenticated request to a not-yet-built command adapter -> 404 (not the
    // URI store); anonymous would be 401 (session gate first). `url-pairs` is
    // now wired (02.0), so use an unregistered admin API path for the 404.
    auto authed = Harness::req(bhttp::verb::get, "/admin/api/v1/not-built-yet");
    authed.set(bhttp::field::cookie, "admin_session=" + token);
    BOOST_TEST(h.dispatch(authed).result_int() == 404);

    auto anon = Harness::req(bhttp::verb::get, "/admin/api/v1/not-built-yet");
    BOOST_TEST(h.dispatch(anon).result_int() == 401);
}

// Review item 6: idle and absolute session expiry are driven through the FULL
// router (not just the middleware in isolation) with an injected ManualClock,
// so the clock is threaded all the way from buildAdminRouter into the
// middleware.
BOOST_AUTO_TEST_CASE(router_enforces_idle_and_absolute_expiry_with_manual_clock)
{
    Harness h;
    auto login = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    login.set(bhttp::field::content_type, "application/json");
    login.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
    login.prepare_payload();
    const std::string token = cookie_token(h.dispatch(login));
    const std::string sid = h.svc->introspect(token).session_id;

    h.config.admin.session_idle_seconds = 1800;
    h.config.admin.session_absolute_seconds = 28800;
    const long long t0 = 5'000'000;

    // Dispatch auth.me through a router whose middleware reads @p now_epoch.
    const auto me_at = [&](long long now_epoch)
    {
        const std::chrono::seconds secs(now_epoch);
        const std::chrono::system_clock::time_point now_tp(secs);
        auto clock = std::make_shared<ManualClock>(now_tp);
        admin::AdminRouter router = admin::AdminRouterBuilder::buildAdminRouter(
            h.svc,
            composition::shareRegistry(h.runtime),
            h.config.admin,
            nullptr,
            {},
            clock);
        auto me = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
        me.set(bhttp::field::cookie, "admin_session=" + token);
        return router.dispatch(me, h.config, false, std::nullopt).result_int();
    };

    // Baseline the session timestamps so idle/absolute are measured from t0.
    h.db << "UPDATE auth_sessions SET created_at = :c, last_used_at = :u "
            "WHERE id = :id",
        soci::use(t0), soci::use(t0), soci::use(sid);
    BOOST_TEST(me_at(t0 + 100) == 200);  // within the idle window -> ok
    // Idle expiry (one second past the window). Re-baseline because the OK
    // above bumped last_used_at.
    h.db << "UPDATE auth_sessions SET created_at = :c, last_used_at = :u "
            "WHERE id = :id",
        soci::use(t0), soci::use(t0), soci::use(sid);
    BOOST_TEST(me_at(t0 + 1801) == 401);  // idle-expired

    // Absolute expiry: recently active (not idle) but created long ago -> 401.
    const long long recent = t0 + 28'750;
    h.db << "UPDATE auth_sessions SET created_at = :c, last_used_at = :u "
            "WHERE id = :id",
        soci::use(t0), soci::use(recent), soci::use(sid);
    BOOST_TEST(me_at(t0 + 28'801) == 401);  // absolute-expired
}

BOOST_AUTO_TEST_CASE(read_only_user_role_is_mapped_to_read_only)
{
    Harness h;
    h.users.createUser("viewer", h.hasher.hashPassword("pw"), ControlSet::User);
    auto req = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    req.set(bhttp::field::content_type, "application/json");
    req.body() = "{\"username\":\"viewer\",\"password\":\"pw\"}";
    req.prepare_payload();
    const auto res = h.dispatch(req);
    BOOST_TEST(res.result_int() == 200);
    BOOST_TEST(res.body().find("\"role\":\"read-only\"") != std::string::npos);
    // A read-only user does not hold the manage-users UI hint.
    BOOST_TEST(res.body().find("console_users:manage") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(error_responses_carry_admin_security_headers)
{
    Harness h;
    const auto has_headers = [](const bhttp::response<bhttp::string_body>& r)
    {
        return r["X-Content-Type-Options"] == "nosniff"
            && r["X-Frame-Options"] == "DENY"
            && r["Referrer-Policy"] == "no-referrer"
            && r[bhttp::field::cache_control] == "no-store";
    };

    // 401 (anonymous me)
    auto me = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    const auto r401 = h.dispatch(me);
    BOOST_TEST(r401.result_int() == 401);
    BOOST_TEST(has_headers(r401));

    // 403 (logout with session but no CSRF)
    auto login = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/login");
    login.set(bhttp::field::content_type, "application/json");
    login.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
    login.prepare_payload();
    const std::string token = cookie_token(h.dispatch(login));
    auto logout = Harness::req(bhttp::verb::post, "/admin/api/v1/auth/logout");
    logout.set(bhttp::field::cookie, "admin_session=" + token);
    logout.set(bhttp::field::content_type, "application/json");
    const auto r403 = h.dispatch(logout);
    BOOST_TEST(r403.result_int() == 403);
    BOOST_TEST(has_headers(r403));

    // 404 (unregistered admin command route, authenticated). `url-pairs` is now
    // wired (02.0), so use an unregistered admin API path here.
    auto missing =
        Harness::req(bhttp::verb::get, "/admin/api/v1/not-built-yet");
    missing.set(bhttp::field::cookie, "admin_session=" + token);
    const auto r404 = h.dispatch(missing);
    BOOST_TEST(r404.result_int() == 404);
    BOOST_TEST(has_headers(r404));
}

// R8: the login throttle returns 429 WITHOUT verifying credentials once the
// per-(peer,username) or per-peer cap is hit; the verifier is never called on
// the refused attempt.
BOOST_AUTO_TEST_CASE(login_throttle_returns_429_without_verifying)
{
    soci::session db(soci::sqlite3, ":memory:");
    UserCredentialsRepository users(db);
    AuthSessionRepository sessions(db);
    CountingHasher hasher;
    TokenGenerator tokenGen;
    AuthAuditLogRepository audit(db);
    AuthBrokerService broker(
        users, sessions, hasher, tokenGen, audit, std::chrono::hours(8));
    SystemClock clock;
    InMemoryRateLimiter limiter(clock);
    createSchema(db);
    users.createUser("admin", hasher.hashPassword("secret"), ControlSet::Admin);

    admin::AdminAuthService svc(broker, limiter, /*limit=*/3, /*window=*/60);

    // First 3 attempts consume the window (each verifies once).
    for (int i = 0; i < 3; ++i) {
        const admin::LoginOutcome out = svc.login("peerA", "admin", "wrong");
        BOOST_TEST(!out.ok);
        BOOST_TEST(!out.rate_limited);
    }
    const int calls_after_window = hasher.verify_calls;

    // The 4th attempt is throttled: 429, and the verifier is NOT called.
    const admin::LoginOutcome refused = svc.login("peerA", "admin", "secret");
    BOOST_TEST(refused.rate_limited);
    BOOST_TEST(!refused.ok);
    BOOST_TEST(hasher.verify_calls == calls_after_window);

    // Global per-peer spray cap: a DIFFERENT username from the same peer is
    // also throttled (the per-peer counter is already exhausted).
    const admin::LoginOutcome spray = svc.login("peerA", "someone-else", "x");
    BOOST_TEST(spray.rate_limited);
    BOOST_TEST(hasher.verify_calls == calls_after_window);

    // A different peer is unaffected (independent counter) and does verify.
    const admin::LoginOutcome other_peer = svc.login("peerB", "admin", "wrong");
    BOOST_TEST(!other_peer.rate_limited);
    BOOST_TEST(hasher.verify_calls > calls_after_window);
}

// IMPL-5/fix 6: the static SPA under /admin is Host-gated too. A good Host
// serves index.html; a rebound Host is refused (404) before the bundle loads.
BOOST_AUTO_TEST_CASE(static_spa_is_host_gated)
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path()
        / ("admin_host_gate_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    {
        std::ofstream(dir / "index.html") << "<html>ok</html>";
    }

    Harness h;
    h.config.admin.assets_dir = dir.string();
    // Rebuild the router so the static handler points at the temp asset dir.
    admin::AdminRouter router = admin::AdminRouterBuilder::buildAdminRouter(
        h.svc, composition::shareRegistry(h.runtime), h.config.admin);

    auto good = Harness::req(bhttp::verb::get, "/admin/", "127.0.0.1:9000");
    BOOST_TEST(router.dispatch(good, h.config, false, std::nullopt).result_int()
               == 200);

    auto evil = Harness::req(bhttp::verb::get, "/admin/", "evil.example:9000");
    BOOST_TEST(router.dispatch(evil, h.config, false, std::nullopt).result_int()
               == 404);

    std::error_code ec;
    fs::remove_all(dir, ec);
}
