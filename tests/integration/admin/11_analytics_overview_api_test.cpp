#define BOOST_TEST_MODULE admin_analytics_overview_api_test
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/analytics/click_event.hpp"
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
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

// Test type: integration (admin router over the auth stack + command registry +
// shared click/link stores).
// Scenario: GET /admin/api/v1/analytics/overview -> analytics.overview via the
// object route (ADR 0004 §6/§7). A populated range returns the documented
// {range,totals,series} shape with real redirect totals; identity totals read 0
// (pre-05.0); minute bucket, 367-day span and an undeclared param are 400;
// anonymous is 401.
// On failure first check: AdminCommandEndpoints::runObjectRoute, the
// analytics.overview descriptor (analytics_commands.cpp), and
// AdminAnalyticsService.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

// The process-global in-memory click repository the redirect path writes and
// the admin analytics service reads (defined in request_handlers.cpp, namespace
// url_shortener).
namespace url_shortener
{
namespace storage::memory
{
class InMemoryClickEventRepository;
}
storage::memory::InMemoryClickEventRepository& analyticsClickRepository();
}  // namespace url_shortener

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

analytics::ClickEvent clickAt(long long epoch,
                              const std::string& slug,
                              std::uint16_t status)
{
    analytics::ClickEvent e;
    e.event_id =
        slug + "-" + std::to_string(epoch) + "-" + std::to_string(status);
    e.occurred_at =
        std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
    e.slug = slug;
    e.link_id = "lid-" + slug;
    e.domain = "example.test";
    e.status_code = status;
    return e;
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

    static bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                                  const std::string& target)
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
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

    bhttp::response<bhttp::string_body> overview(const std::string& token,
                                                 const std::string& query)
    {
        auto r =
            req(bhttp::verb::get, "/admin/api/v1/analytics/overview" + query);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatch(r);
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(populated_range_returns_overview_shape)
{
    Harness h;
    // Unique slug so the count is deterministic against the process-global
    // store.
    const std::string slug = "ovw-11-alpha";
    analyticsClickRepository().InsertBatch({clickAt(1'700'000'100, slug, 301),
                                            clickAt(1'700'000'200, slug, 302),
                                            clickAt(1'700'000'300, slug, 404)});

    const std::string token = h.login();
    const auto res = h.overview(
        token, "?from=1700000000&to=1700003600&bucket=hour&slug=" + slug);
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    const std::string& body = res.body();
    // Documented keys present.
    BOOST_TEST(body.find("\"range\":{") != std::string::npos);
    BOOST_TEST(body.find("\"bucket\":\"hour\"") != std::string::npos);
    BOOST_TEST(body.find("\"totals\":{") != std::string::npos);
    BOOST_TEST(body.find("\"series\":{") != std::string::npos);
    BOOST_TEST(body.find("\"redirects\":3") != std::string::npos);
    BOOST_TEST(body.find("\"successful_redirects\":2") != std::string::npos);
    BOOST_TEST(body.find("\"failed_redirects\":1") != std::string::npos);
    // Identity totals read zero before Tasks 05.0/06.0.
    BOOST_TEST(body.find("\"unique_visitor_profiles\":0") != std::string::npos);
    BOOST_TEST(body.find("\"suspicious\":[]") != std::string::npos);
    // The explicit tracking-availability flag is present (false pre-05.0: the
    // SQL/default adapter reports the identity tables do not exist yet).
    BOOST_TEST(body.find("\"tracking\":{\"available\":false}")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(default_range_is_200)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.overview(token, "");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"totals\":{") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(minute_bucket_is_400)
{
    Harness h;
    const std::string token = h.login();
    const auto res =
        h.overview(token, "?from=1700000000&to=1700003600&bucket=minute");
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(span_over_366_days_is_400)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.overview(token, "?from=0&to=31708800");  // 367 days
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(undeclared_parameter_is_400)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.overview(token, "?page=1");  // list-only param
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(anonymous_request_is_401)
{
    Harness h;
    auto r = Harness::req(bhttp::verb::get, "/admin/api/v1/analytics/overview");
    const auto res = h.dispatch(r);
    BOOST_REQUIRE_EQUAL(res.result_int(), 401);
    BOOST_TEST(res.body().find("\"code\":\"not_authenticated\"")
               != std::string::npos);
}
