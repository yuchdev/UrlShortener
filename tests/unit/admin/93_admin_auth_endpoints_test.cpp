#define BOOST_TEST_MODULE admin_auth_endpoints_test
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

#include "url_shortener/admin/http/admin_auth_endpoints.hpp"
#include "url_shortener/admin/http/admin_csrf.hpp"
#include "url_shortener/admin/http/admin_session_middleware.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/i_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"

// Test type: unit (AdminAuthEndpoints called directly, no router/middleware).
// Scenario: every branch of the transport-auth endpoints (ADR 0004 §2/§4) -
// login's Host allowlist (401), Content-Type gate (415), malformed / missing /
// over-long fields (401, no credential work), throttle (429), fail-closed
// limiter error (503 busy), bad credentials (401 "invalid credentials"), and
// success (200 identity + derived csrf_token, token ONLY in Set-Cookie, Secure
// iff TLS); logout revokes the session and clears the cookie (204); me runs
// the auth.me registry command as the caller, injects csrf_token brace-aware,
// falls back to the identity payload for a non-object result, and maps a
// command failure to 500 internal_error.
// Collaborators: a real AuthBrokerService over in-memory SQLite, a real or
// failing login limiter, and a test CommandRegistry with stub auth.me handlers.
// On failure first check: AdminAuthEndpoints::login/logout/me in
// src/admin/http/admin_auth_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const std::string k_host = "127.0.0.1:9000";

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

/// @brief A login limiter whose Allow always reports a backend error, driving
/// the fail-closed `503 busy` login branch.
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
        RateLimitDecision decision;
        decision.allowed = false;
        return decision;
    }
};

/// @brief A stub `auth.me` command returning @p result_json verbatim.
commands::CommandDescriptor stubMe(const std::string& result_json)
{
    commands::CommandDescriptor d;
    d.name = "auth.me";
    d.summary = "stub identity";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    d.handler = [result_json](commands::CommandContext&,
                              const commands::ArgsView&)
    {
        commands::CommandResult r;
        r.result_json = result_json;
        return r;
    };
    return d;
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
    ServerConfig config;

    Env()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        users.createUser(
            "viewer", hasher.hashPassword("viewpw"), ControlSet::User);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        config.admin.session_absolute_seconds = 43200;
    }

    std::shared_ptr<admin::AdminAuthService> service(
        std::uint64_t login_limit = 100)
    {
        return std::make_shared<admin::AdminAuthService>(
            broker, limiter, login_limit, 60);
    }

    admin::AdminAuthEndpoints endpoints(
        std::shared_ptr<admin::AdminAuthService> svc,
        std::shared_ptr<commands::CommandRegistry> registry = nullptr)
    {
        if (!registry) {
            registry = std::make_shared<commands::CommandRegistry>();
        }
        return admin::AdminAuthEndpoints(
            std::move(svc), std::move(registry), config.admin);
    }
};

bhttp::request<bhttp::string_body> loginReq(
    const std::string& body,
    const std::string& host = k_host,
    const std::optional<std::string>& content_type = "application/json")
{
    bhttp::request<bhttp::string_body> r {
        bhttp::verb::post, "/admin/api/v1/auth/login", 11};
    r.set(bhttp::field::host, host);
    if (content_type) {
        r.set(bhttp::field::content_type, *content_type);
    }
    r.body() = body;
    r.prepare_payload();
    return r;
}

std::string credentials(const std::string& user, const std::string& pw)
{
    return "{\"username\":\"" + user + "\",\"password\":\"" + pw + "\"}";
}

bhttp::request<bhttp::string_body> getReq(const std::string& target)
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::get, target, 11};
    r.set(bhttp::field::host, k_host);
    return r;
}

std::string header(const bhttp::response<bhttp::string_body>& res,
                   bhttp::field field)
{
    const auto it = res.find(field);
    return it == res.end() ? std::string {} : std::string(it->value());
}

std::string sessionToken(const bhttp::response<bhttp::string_body>& res)
{
    const std::string cookie = header(res, bhttp::field::set_cookie);
    const std::string key = "admin_session=";
    if (cookie.rfind(key, 0) != 0) {
        return {};
    }
    return cookie.substr(key.size(), cookie.find(';') - key.size());
}

bool contains(const std::string& haystack, const std::string& needle)
{
    return haystack.find(needle) != std::string::npos;
}

admin::AdminAuthDecision decisionFor(const std::string& principal,
                                     ControlSet role,
                                     const std::string& csrf,
                                     const std::string& raw_token = {})
{
    admin::AdminAuthDecision d;
    d.authorized = true;
    d.caller.principal = principal;
    d.caller.control_set = role;
    d.caller.transport = "admin";
    d.csrf_token = csrf;
    d.raw_token = raw_token;
    return d;
}

const std::optional<boost::asio::ip::address> k_peer =
    boost::asio::ip::make_address("127.0.0.1");

}  // namespace

// --- login ------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(login_success_sets_cookie_and_returns_identity)
{
    Env env;
    auto svc = env.service();
    const auto ep = env.endpoints(svc);

    const auto res = ep.login(
        loginReq(credentials("admin", "secret")), env.config, false, k_peer);
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);

    const std::string token = sessionToken(res);
    BOOST_REQUIRE(!token.empty());
    const std::string cookie = header(res, bhttp::field::set_cookie);
    BOOST_TEST(contains(cookie, "; HttpOnly"));
    BOOST_TEST(contains(cookie, "; SameSite=Strict"));
    BOOST_TEST(contains(cookie, "; Path=/admin"));
    BOOST_TEST(contains(cookie, "; Max-Age=43200"));
    BOOST_TEST(!contains(cookie, "Secure"));  // plain-HTTP loopback
    BOOST_TEST(header(res, bhttp::field::content_type) == "application/json");
    BOOST_TEST(header(res, bhttp::field::x_content_type_options) == "nosniff");

    // Identity + derived csrf in the body; the raw token never is.
    const admin::SessionView view = svc->introspect(token);
    BOOST_REQUIRE(view.active);
    const std::string csrf = admin::deriveCsrfToken(k_key, view.session_id);
    BOOST_TEST(contains(res.body(), "\"username\":\"admin\""));
    BOOST_TEST(contains(res.body(), "\"permissions\":["));
    BOOST_TEST(contains(res.body(), "\"csrf_token\":\"" + csrf + "\""));
    BOOST_TEST(!contains(res.body(), token));
}

BOOST_AUTO_TEST_CASE(login_over_tls_marks_cookie_secure)
{
    Env env;
    const auto ep = env.endpoints(env.service());
    const auto res = ep.login(
        loginReq(credentials("admin", "secret")), env.config, true, k_peer);
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(contains(header(res, bhttp::field::set_cookie), "; Secure"));
}

BOOST_AUTO_TEST_CASE(login_rejects_host_outside_allowlist)
{
    Env env;
    auto svc = env.service(1);
    const auto ep = env.endpoints(svc);
    const auto res = ep.login(loginReq(credentials("admin", "secret"),
                                       "evil.example:9000"),
                              env.config,
                              false,
                              k_peer);
    BOOST_TEST(res.result_int() == 401);
    BOOST_TEST(contains(res.body(), "\"code\":\"not_authenticated\""));
    BOOST_TEST(header(res, bhttp::field::set_cookie).empty());
    // No throttle slot consumed: the (limit 1) budget still admits a login.
    BOOST_TEST(svc->login("127.0.0.1", "admin", "secret").ok);
}

BOOST_AUTO_TEST_CASE(login_host_check_is_case_insensitive)
{
    Env env;
    env.config.admin.bind_address = "localhost";
    const auto ep = env.endpoints(env.service());
    const auto res = ep.login(
        loginReq(credentials("admin", "secret"), "LOCALHOST:9000"),
        env.config,
        false,
        k_peer);
    BOOST_TEST(res.result_int() == 200);
}

BOOST_AUTO_TEST_CASE(login_requires_json_content_type)
{
    Env env;
    const auto ep = env.endpoints(env.service());
    const auto form = ep.login(
        loginReq("username=admin&password=secret",
                 k_host,
                 std::string("application/x-www-form-urlencoded")),
        env.config,
        false,
        k_peer);
    BOOST_TEST(form.result_int() == 415);
    BOOST_TEST(contains(form.body(), "\"code\":\"unsupported_media_type\""));

    const auto missing = ep.login(
        loginReq(credentials("admin", "secret"), k_host, std::nullopt),
        env.config,
        false,
        k_peer);
    BOOST_TEST(missing.result_int() == 415);
    BOOST_TEST(header(missing, bhttp::field::set_cookie).empty());
}

BOOST_AUTO_TEST_CASE(login_malformed_or_incomplete_body_is_generic_401)
{
    Env env;
    const auto ep = env.endpoints(env.service());
    for (const std::string body : {std::string(R"({"username":"admin"})"),
                                   std::string(R"({"password":"secret"})"),
                                   std::string(R"({"username":1,"password":"secret"})"),
                                   std::string("not json"),
                                   std::string(R"({"username":"admin","username":"x","password":"secret"})"),
                                   std::string()}) {
        const auto res = ep.login(loginReq(body), env.config, false, k_peer);
        BOOST_TEST_INFO("body: " << body);
        BOOST_TEST(res.result_int() == 401);
        BOOST_TEST(contains(res.body(), "\"code\":\"not_authenticated\""));
        BOOST_TEST(header(res, bhttp::field::set_cookie).empty());
    }
}

BOOST_AUTO_TEST_CASE(login_overlong_username_refused_before_throttle)
{
    Env env;
    auto svc = env.service(1);
    const auto ep = env.endpoints(svc);
    const auto res = ep.login(
        loginReq(credentials(std::string(257, 'a'), "secret")),
        env.config,
        false,
        k_peer);
    BOOST_TEST(res.result_int() == 401);
    BOOST_TEST(contains(res.body(), "\"code\":\"not_authenticated\""));
    // The over-long attempt never reached the service, so the single-slot
    // throttle still admits a real login from the same peer.
    const auto ok = ep.login(
        loginReq(credentials("admin", "secret")), env.config, false, k_peer);
    BOOST_TEST(ok.result_int() == 200);
}

BOOST_AUTO_TEST_CASE(login_bad_credentials_are_indistinguishable)
{
    Env env;
    const auto ep = env.endpoints(env.service());
    const auto wrong_pw = ep.login(
        loginReq(credentials("admin", "nope")), env.config, false, k_peer);
    const auto no_user = ep.login(
        loginReq(credentials("ghost", "secret")), env.config, false, k_peer);
    for (const auto* res : {&wrong_pw, &no_user}) {
        BOOST_TEST(res->result_int() == 401);
        BOOST_TEST(contains(res->body(), "\"code\":\"not_authenticated\""));
        BOOST_TEST(contains(res->body(), "invalid credentials"));
        BOOST_TEST(header(*res, bhttp::field::set_cookie).empty());
    }
}

BOOST_AUTO_TEST_CASE(login_decodes_json_escapes_in_password)
{
    Env env;
    env.users.createUser(
        "esc", env.hasher.hashPassword("pa\"ss\\word"), ControlSet::User);
    const auto ep = env.endpoints(env.service());
    const auto res = ep.login(loginReq(R"({"username":"esc","password":"pa\"ss\\word"})"),
                              env.config,
                              false,
                              k_peer);
    BOOST_TEST(res.result_int() == 200);
}

BOOST_AUTO_TEST_CASE(login_throttled_is_429_without_cookie)
{
    Env env;
    const auto ep = env.endpoints(env.service(1));
    (void)ep.login(
        loginReq(credentials("admin", "nope")), env.config, false, k_peer);
    // Over the budget: refused before the credential check, even when correct.
    const auto res = ep.login(
        loginReq(credentials("admin", "secret")), env.config, false, k_peer);
    BOOST_TEST(res.result_int() == 429);
    BOOST_TEST(contains(res.body(), "\"code\":\"rate_limited\""));
    BOOST_TEST(header(res, bhttp::field::set_cookie).empty());
}

BOOST_AUTO_TEST_CASE(login_limiter_error_fails_closed_with_503_busy)
{
    Env env;
    FailingRateLimiter failing;
    auto svc = std::make_shared<admin::AdminAuthService>(
        env.broker, failing, 100, 60);
    const auto ep = env.endpoints(svc);
    const auto right = ep.login(
        loginReq(credentials("admin", "secret")), env.config, false, k_peer);
    const auto wrong = ep.login(
        loginReq(credentials("admin", "nope")), env.config, false, k_peer);
    for (const auto* res : {&right, &wrong}) {
        BOOST_TEST(res->result_int() == 503);
        BOOST_TEST(contains(res->body(), "\"code\":\"busy\""));
        BOOST_TEST(header(*res, bhttp::field::set_cookie).empty());
    }
}

BOOST_AUTO_TEST_CASE(login_without_peer_still_works)
{
    Env env;
    const auto ep = env.endpoints(env.service());
    const auto res = ep.login(loginReq(credentials("admin", "secret")),
                              env.config,
                              false,
                              std::nullopt);
    BOOST_TEST(res.result_int() == 200);
}

// --- logout -----------------------------------------------------------------

BOOST_AUTO_TEST_CASE(logout_revokes_session_and_clears_cookie)
{
    Env env;
    auto svc = env.service();
    const auto ep = env.endpoints(svc);
    const admin::LoginOutcome login = svc->login("127.0.0.1", "admin", "secret");
    BOOST_REQUIRE(login.ok);
    BOOST_REQUIRE(svc->introspect(login.raw_token).active);

    bhttp::request<bhttp::string_body> req {
        bhttp::verb::post, "/admin/api/v1/auth/logout", 11};
    req.set(bhttp::field::host, k_host);
    for (const bool tls : {false, true}) {
        const auto res = ep.logout(
            req,
            env.config,
            tls,
            decisionFor("admin", ControlSet::Admin, "csrf", login.raw_token),
            k_peer);
        BOOST_TEST(res.result_int() == 204);
        BOOST_TEST(res.body().empty());
        const std::string cookie = header(res, bhttp::field::set_cookie);
        BOOST_TEST(cookie.rfind("admin_session=;", 0) == 0);
        BOOST_TEST(contains(cookie, "; Max-Age=0"));
        BOOST_TEST(contains(cookie, "; Secure") == tls);
        BOOST_TEST(header(res, bhttp::field::x_content_type_options)
                   == "nosniff");
    }
    BOOST_TEST(!svc->introspect(login.raw_token).active);
}

// --- me ---------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(me_injects_csrf_into_command_result)
{
    Env env;
    auto registry = std::make_shared<commands::CommandRegistry>();
    registry->add(stubMe(
        R"({"username":"admin","meta":{"note":"has } brace"},"csrf_token":"stale"})"));
    const auto ep = env.endpoints(env.service(), registry);

    const auto res = ep.me(getReq("/admin/api/v1/auth/me"),
                           env.config,
                           false,
                           decisionFor("admin", ControlSet::Admin, "fresh-csrf"));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(header(res, bhttp::field::content_type) == "application/json");
    BOOST_TEST(header(res, bhttp::field::x_content_type_options) == "nosniff");
    BOOST_TEST(res.body()
               == R"({"username":"admin","meta":{"note":"has } brace"},"csrf_token":"fresh-csrf"})");
}

BOOST_AUTO_TEST_CASE(me_non_object_result_falls_back_to_identity)
{
    Env env;
    auto registry = std::make_shared<commands::CommandRegistry>();
    registry->add(stubMe("[1,2,3]"));
    const auto ep = env.endpoints(env.service(), registry);

    const auto res = ep.me(getReq("/admin/api/v1/auth/me"),
                           env.config,
                           false,
                           decisionFor("viewer", ControlSet::User, "c1"));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(contains(res.body(), "\"username\":\"viewer\""));
    BOOST_TEST(contains(res.body(), "\"role\":\""
                                        + admin::adminRoleString(ControlSet::User)
                                        + "\""));
    BOOST_TEST(contains(res.body(), "\"csrf_token\":\"c1\""));
}

BOOST_AUTO_TEST_CASE(me_command_failure_maps_to_500)
{
    Env env;
    // An empty registry: auth.me is unknown, so execute() reports !ok.
    const auto ep = env.endpoints(env.service());
    const auto res = ep.me(getReq("/admin/api/v1/auth/me"),
                           env.config,
                           false,
                           decisionFor("admin", ControlSet::Admin, "c"));
    BOOST_TEST(res.result_int() == 500);
    BOOST_TEST(contains(res.body(), "\"code\":\"internal_error\""));
    BOOST_TEST(!contains(res.body(), "csrf_token"));
}

// --- construction -------------------------------------------------------------

BOOST_AUTO_TEST_CASE(endpoints_copy_admin_config_at_construction)
{
    Env env;
    auto ep = env.endpoints(env.service());
    // Mutating the source config afterwards must not affect the endpoints.
    env.config.admin.session_absolute_seconds = 1;
    env.config.admin.bind_address = "10.9.9.9";
    const auto res = ep.login(
        loginReq(credentials("admin", "secret")), env.config, false, k_peer);
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(contains(header(res, bhttp::field::set_cookie), "; Max-Age=43200"));
}
