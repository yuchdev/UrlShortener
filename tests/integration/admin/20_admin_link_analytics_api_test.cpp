#define BOOST_TEST_MODULE admin_link_analytics_api_test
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
#include "url_shortener/app/link_command_service.hpp"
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
// shared click/link stores, Task 04.0/02).
// Scenario: the six per-link analytics routes. A seeded link returns the
// documented key sets; the events route scopes by EXACT slug (no cross-match
// with a substring slug or a link whose domain contains the slug) and never
// emits client_id_hash (T-158/T-159); an unknown slug is 404, an invalid slug
// 400, an undeclared parameter 400, a 367-day span 400; a wrong method on an
// exact and a template admin path is 405 + Allow (ruling c).
// On failure first check: AdminCommandEndpoints::dispatch/runListRoute/
// runObjectRoute, the analytics.link* descriptors, AdminAnalyticsService.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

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

// Seeds an event a few seconds before "now" so the default last-24h admin
// window (SystemClock) includes it.
analytics::ClickEvent recentEvent(int seconds_ago,
                                  const std::string& slug,
                                  std::uint16_t status,
                                  const std::string& domain,
                                  const std::string& referrer)
{
    analytics::ClickEvent e;
    e.event_id = slug + "-evt-" + std::to_string(seconds_ago);
    e.occurred_at =
        std::chrono::system_clock::now() - std::chrono::seconds(seconds_ago);
    e.slug = slug;
    e.link_id = "lid-" + slug;
    e.domain = domain;
    e.status_code = status;
    e.referrer = referrer;
    e.client_id_hash = "HASH_MUST_NOT_LEAK";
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
        config.shortener_base_domain = "http://sho.rt";

        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc, composition::shareRegistry(runtime), config.admin));
    }

    void createLink(const std::string& slug, const std::string& url)
    {
        app::CreateLinkCommand cmd;
        cmd.target_url = url;
        cmd.slug = slug;
        const app::Result<app::LinkView> r =
            runtime->link_service->CreateLink(cmd);
        BOOST_REQUIRE_MESSAGE(r.ok(), "create " << slug << " failed");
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

    std::string token;
    std::string csrf;

    void login()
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
        token = s.substr(start, end - start);
        // Extract csrf_token from the login body for the 405 mutating probes.
        const std::string& body = res.body();
        const std::string ck = "\"csrf_token\":\"";
        const auto cp = body.find(ck);
        if (cp != std::string::npos) {
            const auto cs = cp + ck.size();
            const auto ce = body.find('"', cs);
            csrf = body.substr(cs, ce - cs);
        }
    }

    bhttp::response<bhttp::string_body> get(const std::string& target)
    {
        auto r = req(bhttp::verb::get, target);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatch(r);
    }

    bhttp::response<bhttp::string_body> post(const std::string& target)
    {
        auto r = req(bhttp::verb::post, target);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        r.set(bhttp::field::content_type, "application/json");
        r.set("X-CSRF-Token", csrf);
        r.body() = "{}";
        r.prepare_payload();
        return dispatch(r);
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(six_routes_and_events_isolation)
{
    Harness h;
    // abx is a substring of abxy; zdomn's target domain contains "abx".
    h.createLink("abx", "http://one.test/");
    h.createLink("abxy", "http://two.test/");
    h.createLink("zdomn", "http://abx.evil.test/");
    analyticsClickRepository().InsertBatch({
        recentEvent(30, "abx", 301, "one.test", "https://ref-one.test/"),
        recentEvent(20, "abx", 404, "one.test", "https://ref-two.test/"),
        recentEvent(25, "abxy", 301, "two.test", "https://ref-elsewhere.test/"),
        recentEvent(15, "zdomn", 301, "abx.evil.test", "https://ref-z.test/"),
    });
    h.login();

    const std::string base = "/admin/api/v1/analytics/links";

    // analytics.links (list).
    auto links = h.get(base);
    BOOST_REQUIRE_EQUAL(links.result_int(), 200);
    BOOST_TEST(links.body().find("\"items\":") != std::string::npos);
    BOOST_TEST(links.body().find("\"tracking\":{\"available\":false}")
               != std::string::npos);
    BOOST_TEST(links.body().find("client_id_hash") == std::string::npos);

    // analytics.link (detail).
    auto detail = h.get(base + "/abx");
    BOOST_REQUIRE_EQUAL(detail.result_int(), 200);
    BOOST_TEST(detail.body().find("\"slug\":\"abx\"") != std::string::npos);
    BOOST_TEST(detail.body().find("\"status\":") != std::string::npos);
    BOOST_TEST(detail.body().find("\"suspicious_pct\":") != std::string::npos);

    // analytics.link_timeseries.
    auto ts = h.get(base + "/abx/timeseries?from=1700000000&to=1700003600"
                           "&bucket=hour");
    BOOST_REQUIRE_EQUAL(ts.result_int(), 200);
    BOOST_TEST(ts.body().find("\"buckets\":[") != std::string::npos);

    // analytics.link_referrers: REAL click-event data for abx only.
    auto refs = h.get(base + "/abx/referrers");
    BOOST_REQUIRE_EQUAL(refs.result_int(), 200);
    BOOST_TEST(refs.body().find("\"items\":") != std::string::npos);
    BOOST_TEST(refs.body().find("\"truncated\":false") != std::string::npos);
    // Referrers are reduced to their origin (no trailing path/slash, ruling c).
    BOOST_TEST(refs.body().find("https://ref-one.test\"") != std::string::npos);
    BOOST_TEST(refs.body().find("https://ref-two.test\"") != std::string::npos);
    // abxy's and zdomn's referrers never appear (exact-slug scope).
    BOOST_TEST(refs.body().find("ref-elsewhere.test") == std::string::npos);
    BOOST_TEST(refs.body().find("ref-z.test") == std::string::npos);
    BOOST_TEST(refs.body().find("client_id_hash") == std::string::npos);

    // analytics.link_visitors (empty + tracking flag).
    auto vis = h.get(base + "/abx/visitors");
    BOOST_REQUIRE_EQUAL(vis.result_int(), 200);
    BOOST_TEST(vis.body().find("\"items\":[]") != std::string::npos);
    BOOST_TEST(vis.body().find("\"tracking\":{\"available\":false}")
               != std::string::npos);

    // analytics.link_events: exact slug; only abx's two events; no leak.
    auto ev = h.get(base + "/abx/events");
    BOOST_REQUIRE_EQUAL(ev.result_int(), 200);
    BOOST_TEST(ev.body().find("\"total\":2") != std::string::npos);
    BOOST_TEST(ev.body().find("abxy-") == std::string::npos);
    BOOST_TEST(ev.body().find("zdomn-") == std::string::npos);
    BOOST_TEST(ev.body().find("client_id_hash") == std::string::npos);
    BOOST_TEST(ev.body().find("\"event_id\":") != std::string::npos);
    BOOST_TEST(ev.body().find("\"user_agent\":") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(unknown_slug_is_404_across_per_link_routes)
{
    Harness h;
    h.login();
    const std::string base = "/admin/api/v1/analytics/links";
    BOOST_TEST(h.get(base + "/nope").result_int() == 404);
    BOOST_TEST(h.get(base + "/nope/timeseries").result_int() == 404);
    BOOST_TEST(h.get(base + "/nope/referrers").result_int() == 404);
    BOOST_TEST(h.get(base + "/nope/visitors").result_int() == 404);
    BOOST_TEST(h.get(base + "/nope/events").result_int() == 404);
}

BOOST_AUTO_TEST_CASE(invalid_slug_and_bad_params_are_400)
{
    // These rejections all fire before the command (slug decode / param gate /
    // time-range parse), so no link needs to exist.
    Harness h;
    h.login();
    const std::string base = "/admin/api/v1/analytics/links";
    // Invalid slug (too short) -> 400 invalid_request, no command.
    BOOST_TEST(h.get(base + "/ab").result_int() == 400);
    // Undeclared parameter on the events list route.
    BOOST_TEST(h.get(base + "/abx/events?bogus=1").result_int() == 400);
    // 367-day span.
    BOOST_TEST(h.get(base + "/abx/events?from=0&to=31708800").result_int()
               == 400);
}

BOOST_AUTO_TEST_CASE(wrong_method_is_405_on_exact_and_template)
{
    // The 405 is decided at method dispatch, before slug decode, so no link is
    // needed.
    Harness h;
    h.login();
    // Exact admin path (overview) with POST -> 405 + Allow (ruling c).
    auto exact = h.post("/admin/api/v1/analytics/overview");
    BOOST_REQUIRE_EQUAL(exact.result_int(), 405);
    BOOST_TEST(std::string(exact[bhttp::field::allow]).find("GET")
               != std::string::npos);
    // Template path (per-link detail) with POST -> 405 + Allow.
    auto tmpl = h.post("/admin/api/v1/analytics/links/abx");
    BOOST_REQUIRE_EQUAL(tmpl.result_int(), 405);
    BOOST_TEST(std::string(tmpl[bhttp::field::allow]).find("GET")
               != std::string::npos);
}
