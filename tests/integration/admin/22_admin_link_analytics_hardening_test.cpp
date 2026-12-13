#define BOOST_TEST_MODULE admin_link_analytics_hardening_test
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
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/analytics/click_event.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/app/link_command_service.hpp"
#include "url_shortener/commands/command_registry.hpp"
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
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

// Test type: integration (per-link analytics read hardening through the real
// admin router; T-158/T-159/T-160, C6/C7, ADR 0004 §7).
// Scenario: none of the six per-link bodies leak client_id_hash; the
// status_code filter is bounded at the HTTP edge (100 ok, 600/non-numeric
// rejected); the 366-day span cap and undeclared-parameter gate fire on every
// route that takes them; a read never writes an admin_audit_log row; an
// anonymous request is 401; the base security headers and Cache-Control:
// no-store ride both a 200 and an error; and a wrong method on every registered
// admin path is 405 + Allow. Boundaries: status 99/100/600/non-numeric; 367-day
// span; bucket-on-events, page-on-timeseries, sort_by-on-events; cookie present
// vs absent; GET vs POST. On failure first check:
// AdminCommandEndpoints::runListRoute/runObjectRoute, TimeRange parsing, the
// analytics.link* descriptors, applyBaseSecurityHeaders.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using url_shortener::storage::inmemory::InMemoryAdminAuditRepository;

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

analytics::ClickEvent recentEvent(int seconds_ago,
                                  const std::string& slug,
                                  std::uint16_t status)
{
    analytics::ClickEvent e;
    e.event_id = slug + "-evt-" + std::to_string(seconds_ago);
    e.occurred_at =
        std::chrono::system_clock::now() - std::chrono::seconds(seconds_ago);
    e.slug = slug;
    e.link_id = "lid-" + slug;
    e.domain = "one.test";
    e.status_code = status;
    e.referrer = "https://ref.test/";
    e.user_agent = "Mozilla/5.0";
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
        std::make_shared<admin::AdminAuthService>(broker, limiter, 1000, 60);
    InMemoryAdminAuditRepository audit_repo;
    std::shared_ptr<admin::PersistentAuditSink> sink;
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        // A read-only operator (ControlSet::User) for authorization tests.
        users.createUser(
            "viewer", hasher.hashPassword("secret"), ControlSet::User);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        config.shortener_base_domain = "http://sho.rt";

        sink = std::make_shared<admin::PersistentAuditSink>(
            audit_repo, observability::Logger("test-admin-audit"));
        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        opts.audit_sink = sink;
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc,
            composition::shareRegistry(runtime),
            config.admin,
            sink,
            "test-salt"));
    }

    void createLink(const std::string& slug, const std::string& url)
    {
        app::CreateLinkCommand cmd;
        cmd.target_url = url;
        cmd.slug = slug;
        BOOST_REQUIRE(runtime->link_service->CreateLink(cmd).ok());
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

    void login(const std::string& user = "admin",
               const std::string& pw = "secret")
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() =
            "{\"username\":\"" + user + "\",\"password\":\"" + pw + "\"}";
        r.prepare_payload();
        const auto res = dispatch(r);
        BOOST_REQUIRE_EQUAL(res.result_int(), 200);
        const auto header = res[bhttp::field::set_cookie];
        const std::string s(header.data(), header.size());
        const std::string key = "admin_session=";
        const auto pos = s.find(key);
        const auto start = pos + key.size();
        const auto end = s.find(';', start);
        token = s.substr(start, end - start);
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

    bhttp::response<bhttp::string_body> getAnon(const std::string& target)
    {
        auto r = req(bhttp::verb::get, target);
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

    std::size_t adminAuditRowCount()
    {
        storage::AdminAuditQuery q;
        storage::AdminAuditPage page;
        std::string err;
        BOOST_REQUIRE(audit_repo.query(q, &page, &err));
        return page.items.size();
    }
};

void assertSecureHeaders(const bhttp::response<bhttp::string_body>& res)
{
    BOOST_TEST(std::string(res["X-Content-Type-Options"]) == "nosniff");
    BOOST_TEST(std::string(res[bhttp::field::cache_control]) == "no-store");
    BOOST_TEST(std::string(res["X-Frame-Options"]) == "DENY");
}

}  // namespace

// None of the six per-link bodies leaks client_id_hash.
BOOST_AUTO_TEST_CASE(no_client_id_hash_in_any_of_the_six_bodies)
{
    Harness h;
    h.createLink("hsh", "http://one.test/");
    analyticsClickRepository().InsertBatch({
        recentEvent(30, "hsh", 301),
        recentEvent(20, "hsh", 404),
    });
    h.login();
    const std::string base = "/admin/api/v1/analytics/links";
    for (const std::string& target :
         {
             base,
             base + "/hsh",
             base + "/hsh/timeseries?from=1700000000&to=1700003600&bucket=hour",
             base + "/hsh/referrers",
             base + "/hsh/visitors",
             base + "/hsh/events",
         })
    {
        BOOST_TEST_INFO("target=" << target);
        const auto res = h.get(target);
        BOOST_REQUIRE_EQUAL(res.result_int(), 200);
        BOOST_TEST(res.body().find("client_id_hash") == std::string::npos);
        BOOST_TEST(res.body().find("HASH_MUST_NOT_LEAK") == std::string::npos);
    }
}

// status_code filter is bounded at the HTTP edge.
BOOST_AUTO_TEST_CASE(status_code_filter_bounds)
{
    Harness h;
    h.createLink("stc", "http://one.test/");
    analyticsClickRepository().InsertBatch({recentEvent(10, "stc", 301)});
    h.login();
    const std::string base = "/admin/api/v1/analytics/links/stc/events";
    BOOST_TEST(h.get(base + "?status_code=100").result_int() == 200);
    BOOST_TEST(h.get(base + "?status_code=599").result_int() == 200);
    BOOST_TEST(h.get(base + "?status_code=600").result_int() == 400);
    BOOST_TEST(h.get(base + "?status_code=99").result_int() == 400);
    BOOST_TEST(h.get(base + "?status_code=abc").result_int() == 400);
}

// The 366-day span cap and undeclared parameters are refused on every route
// that takes them.
BOOST_AUTO_TEST_CASE(time_range_cap_and_undeclared_params_per_route)
{
    Harness h;
    h.createLink("rng", "http://one.test/");
    h.login();
    const std::string base = "/admin/api/v1/analytics/links/rng";
    // 367-day span (> 366 cap) on each range-taking route.
    const std::string span = "?from=0&to=31708800";
    BOOST_TEST(h.get(base + span).result_int() == 400);  // detail
    BOOST_TEST(h.get(base + "/timeseries" + span + "&bucket=hour").result_int()
               == 400);
    BOOST_TEST(h.get(base + "/referrers" + span).result_int() == 400);
    BOOST_TEST(h.get(base + "/events" + span).result_int() == 400);

    // Undeclared parameters per route.
    BOOST_TEST(h.get(base + "/events?bucket=hour").result_int() == 400);
    BOOST_TEST(h.get(base + "/events?sort_by=occurred_at").result_int() == 400);
    BOOST_TEST(h.get(base + "/timeseries?page=2&bucket=hour").result_int()
               == 400);
}

// A read never writes an admin_audit_log row.
BOOST_AUTO_TEST_CASE(reads_write_no_admin_audit_rows)
{
    Harness h;
    h.createLink("aud", "http://one.test/");
    analyticsClickRepository().InsertBatch({recentEvent(10, "aud", 301)});
    h.login();
    const std::string base = "/admin/api/v1/analytics/links";
    h.get(base);
    h.get(base + "/aud");
    h.get(base + "/aud/referrers");
    h.get(base + "/aud/events");
    h.get("/admin/api/v1/url-pairs/aud");
    BOOST_TEST(h.adminAuditRowCount() == 0U);
}

// Defect 5: analytics.links enforces the same status->permission rule as
// link.list. A read-only (User) session may list active links but NOT enumerate
// deleted or all links; an Admin may. The transport adds no permission layer -
// the raise lives on the descriptor (link_status_permission), shared with
// link.list so the two cannot drift.
BOOST_AUTO_TEST_CASE(analytics_links_status_all_deleted_requires_write)
{
    Harness h;
    h.createLink("al-a", "http://one.test/");
    const std::string base = "/admin/api/v1/analytics/links";

    // Read-only session.
    h.login("viewer", "secret");
    BOOST_TEST(h.get(base + "?status=active").result_int() == 200);
    const auto all = h.get(base + "?status=all");
    BOOST_REQUIRE_EQUAL(all.result_int(), 403);
    BOOST_TEST(all.body().find("not_authorized") != std::string::npos);
    const auto deleted = h.get(base + "?status=deleted");
    BOOST_REQUIRE_EQUAL(deleted.result_int(), 403);
    BOOST_TEST(deleted.body().find("not_authorized") != std::string::npos);

    // Admin session: the same filters are allowed (write permission held).
    h.login("admin", "secret");
    BOOST_TEST(h.get(base + "?status=all").result_int() == 200);
    BOOST_TEST(h.get(base + "?status=deleted").result_int() == 200);

    // url-pairs (link.list) has always enforced this; it stays enforced for the
    // read-only session, proving the shared rule.
    h.login("viewer", "secret");
    BOOST_TEST(h.get("/admin/api/v1/url-pairs?status=deleted").result_int()
               == 403);
}

// An anonymous (no cookie) request is 401 not_authenticated.
BOOST_AUTO_TEST_CASE(anonymous_request_is_401)
{
    Harness h;
    const auto res = h.getAnon("/admin/api/v1/analytics/links");
    BOOST_REQUIRE_EQUAL(res.result_int(), 401);
    BOOST_TEST(res.body().find("not_authenticated") != std::string::npos);
}

// Base security headers + no-store ride both a success and an error response.
BOOST_AUTO_TEST_CASE(security_headers_on_success_and_error)
{
    Harness h;
    h.createLink("sec", "http://one.test/");
    h.login();
    const auto ok = h.get("/admin/api/v1/analytics/links/sec");
    BOOST_REQUIRE_EQUAL(ok.result_int(), 200);
    assertSecureHeaders(ok);
    const auto err =
        h.get("/admin/api/v1/analytics/links/sec/events?status_code=600");
    BOOST_REQUIRE_EQUAL(err.result_int(), 400);
    assertSecureHeaders(err);
    const auto anon = h.getAnon("/admin/api/v1/analytics/links");
    BOOST_REQUIRE_EQUAL(anon.result_int(), 401);
    assertSecureHeaders(anon);
}

// A wrong method on every registered admin analytics path is 405 + Allow.
BOOST_AUTO_TEST_CASE(wrong_method_405_on_every_admin_path)
{
    Harness h;
    h.createLink("wmx", "http://one.test/");
    h.login();
    for (const std::string& path :
         {
             std::string("/admin/api/v1/analytics/links"),
             std::string("/admin/api/v1/analytics/links/wmx"),
             std::string("/admin/api/v1/analytics/links/wmx/timeseries"),
             std::string("/admin/api/v1/analytics/links/wmx/referrers"),
             std::string("/admin/api/v1/analytics/links/wmx/visitors"),
             std::string("/admin/api/v1/analytics/links/wmx/events"),
             std::string("/admin/api/v1/analytics/overview"),
         })
    {
        BOOST_TEST_INFO("path=" << path);
        const auto res = h.post(path);  // POST on a GET-only route
        BOOST_REQUIRE_EQUAL(res.result_int(), 405);
        BOOST_TEST(std::string(res[bhttp::field::allow]).find("GET")
                   != std::string::npos);
    }
}
