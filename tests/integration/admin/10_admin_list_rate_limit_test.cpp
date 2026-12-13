#define BOOST_TEST_MODULE admin_list_rate_limit_test
#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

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

// Test type: integration (admin router over the full auth stack, with the list
// rate limiter driven by an injected ManualClock).
// Scenario: the per-session list throttle (security review T-150) answers the
// N+1-th request in a window with 429 rate_limited and runs no command; the
// throttle is keyed on the session id, so a different session is unaffected;
// and the window resets deterministically when the injected clock advances past
// it. Boundaries: exactly `limit` 200s then one 429; a second session still
// 200; a clock advance of window+1 reopens the window. On failure first check:
// AdminCommandEndpoints::runListRoute (rate-limit branch) and the AdminConfig
// admin_list_rate_* fields.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

constexpr std::uint64_t k_limit = 3;
constexpr std::uint32_t k_window = 60;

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
    SystemClock login_clock;
    InMemoryRateLimiter login_limiter {login_clock};
    ServerConfig config;
    app::LinkBackendHandle backend;
    std::shared_ptr<admin::AdminAuthService> svc =
        std::make_shared<admin::AdminAuthService>(
            broker, login_limiter, 1000, 60);
    std::shared_ptr<composition::CommandRuntime> runtime;
    // Drives the list limiter window (and session idle "now"); advanced by
    // hand.
    std::shared_ptr<ManualClock> admin_clock =
        std::make_shared<ManualClock>(std::chrono::system_clock::now());
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        config.admin.admin_list_rate_limit = k_limit;
        config.admin.admin_list_rate_window_seconds = k_window;

        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc,
            composition::shareRegistry(runtime),
            config.admin,
            nullptr,
            "",
            admin_clock));
    }

    static bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                                  const std::string& target)
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }

    bhttp::response<bhttp::string_body> dispatch(
        bhttp::request<bhttp::string_body>& r)
    {
        return router->dispatch(r, config, false, std::nullopt);
    }

    std::string login()
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
        r.prepare_payload();
        const auto res = dispatch(r);
        const auto header = res[bhttp::field::set_cookie];
        const std::string s(header.data(), header.size());
        const std::string key = "admin_session=";
        const auto pos = s.find(key);
        const auto start = pos + key.size();
        const auto end = s.find(';', start);
        return s.substr(start, end - start);
    }

    bhttp::response<bhttp::string_body> list(const std::string& token)
    {
        auto r = req(bhttp::verb::get, "/admin/api/v1/url-pairs");
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatch(r);
    }
};

}  // namespace

// The N+1-th request in a window is 429 rate_limited and carries no page body
// (the command never ran); the window reopens once the clock advances past it.
BOOST_AUTO_TEST_CASE(over_limit_is_429_and_window_resets)
{
    Harness h;
    const std::string token = h.login();

    for (std::uint64_t i = 0; i < k_limit; ++i) {
        const auto ok = h.list(token);
        BOOST_REQUIRE_EQUAL(ok.result_int(), 200);
    }

    const auto limited = h.list(token);
    BOOST_REQUIRE_EQUAL(limited.result_int(), 429);
    BOOST_TEST(limited.body().find("\"code\":\"rate_limited\"")
               != std::string::npos);
    // No command executed: the rate-limit envelope carries no items page.
    BOOST_TEST(limited.body().find("\"items\"") == std::string::npos);
    // The admin security headers still decorate the 429.
    BOOST_TEST(limited["X-Content-Type-Options"] == "nosniff");
    BOOST_TEST(limited[bhttp::field::cache_control] == "no-store");

    // Advancing past the window reopens it.
    h.admin_clock->advance(std::chrono::seconds(k_window + 1));
    const auto after = h.list(token);
    BOOST_REQUIRE_EQUAL(after.result_int(), 200);
}

// The throttle is per session: a second session is unaffected while the first
// is over its limit.
BOOST_AUTO_TEST_CASE(different_session_unaffected)
{
    Harness h;
    const std::string token_a = h.login();
    const std::string token_b = h.login();

    for (std::uint64_t i = 0; i < k_limit; ++i) {
        BOOST_REQUIRE_EQUAL(h.list(token_a).result_int(), 200);
    }
    BOOST_REQUIRE_EQUAL(h.list(token_a).result_int(), 429);

    // Session B has its own fresh window.
    BOOST_REQUIRE_EQUAL(h.list(token_b).result_int(), 200);
}
