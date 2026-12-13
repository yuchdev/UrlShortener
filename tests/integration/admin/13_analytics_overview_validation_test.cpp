#define BOOST_TEST_MODULE admin_analytics_overview_validation_test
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

// Test type: integration (the analytics.overview object route over the full
// admin stack: parameter validation, auth outcomes, rate limiting, timezone
// irrelevance, and the admin security-header choke point).
// Scenario: every malformed parameter (from-only / to-only / from>to /
// non-numeric / negative / overflowing epoch / bad bucket incl. `minute` /
// bad timezone syntax / duplicate parameter / list-only params page & sort_by)
// yields 400 invalid_request in the common envelope; an anonymous or bad-Host
// request is 401 not_authenticated; a read-only session gets the same 200 body
// as an admin; a valid non-UTC timezone is accepted but does not shift bucket
// starts; the per-session rate limit returns 429 with a positive bounded
// Retry-After; and success and error responses both carry the admin security
// headers (nosniff, X-Frame-Options DENY, Cache-Control no-store,
// X-Request-Id). On failure first check: TimeRange::parse / parseAcceptedParams
// in admin_command_endpoints.cpp and decorateAdminApiResponse in
// admin_router_builder.cpp.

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

    explicit Harness(std::uint64_t list_rate_limit = 120)
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        users.createUser(
            "viewer", hasher.hashPassword("secret"), ControlSet::User);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        config.admin.admin_list_rate_limit = list_rate_limit;
        config.admin.admin_list_rate_window_seconds = 60;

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

    std::string login(const std::string& user)
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = "{\"username\":\"" + user + "\",\"password\":\"secret\"}";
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

    bhttp::response<bhttp::string_body> overview(
        const std::string& token,
        const std::string& query,
        const std::string& host = "127.0.0.1:9000")
    {
        auto r = req(
            bhttp::verb::get, "/admin/api/v1/analytics/overview" + query, host);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatch(r);
    }
};

bool isInvalidRequest(const bhttp::response<bhttp::string_body>& res)
{
    return res.result_int() == 400
        && res.body().find("\"code\":\"invalid_request\"") != std::string::npos;
}

}  // namespace

BOOST_AUTO_TEST_CASE(every_parameter_violation_is_400_invalid_request)
{
    Harness h;
    const std::string token = h.login("admin");
    const std::string ok = "?from=1700000000&to=1700003600&bucket=hour";

    // from/to coupling and ordering.
    BOOST_TEST(isInvalidRequest(h.overview(token, "?from=1700000000")));
    BOOST_TEST(isInvalidRequest(h.overview(token, "?to=1700003600")));
    BOOST_TEST(
        isInvalidRequest(h.overview(token, "?from=1700003600&to=1700000000")));
    // Non-numeric, negative, overflowing epochs.
    BOOST_TEST(isInvalidRequest(h.overview(token, "?from=abc&to=def")));
    BOOST_TEST(isInvalidRequest(h.overview(token, "?from=-1&to=1700003600")));
    BOOST_TEST(
        isInvalidRequest(h.overview(token, "?from=0&to=99999999999999999999")));
    // Far-future epoch above the 4,000,000,000 cap (review item 2): one above
    // the bound on `to` (with `from` at the bound, so span/ordering never
    // pre-empt the cap check) is rejected before any `to + 1` arithmetic.
    BOOST_TEST(
        isInvalidRequest(h.overview(token, "?from=4000000000&to=4000000001")));
    // Slug/link_id that fail the real slug/id grammar (review item 3 / T-155):
    // a too-short value is control-byte-free free text but not a valid slug.
    BOOST_TEST(isInvalidRequest(
        h.overview(token, "?from=1700000000&to=1700003600&slug=x")));
    BOOST_TEST(isInvalidRequest(
        h.overview(token, "?from=1700000000&to=1700003600&link_id=y")));
    // Bad bucket vocabulary (incl. the dropped `minute`).
    BOOST_TEST(isInvalidRequest(h.overview(token, ok + "x")));  // bucket=hourx
    BOOST_TEST(isInvalidRequest(
        h.overview(token, "?from=1700000000&to=1700003600&bucket=minute")));
    BOOST_TEST(isInvalidRequest(
        h.overview(token, "?from=1700000000&to=1700003600&bucket=year")));
    // Bad timezone syntax (space + punctuation).
    BOOST_TEST(isInvalidRequest(h.overview(
        token, "?from=1700000000&to=1700003600&timezone=bad%20zone!")));
    // Duplicate parameter.
    BOOST_TEST(isInvalidRequest(h.overview(token, "?bucket=day&bucket=hour")));
    // List-only parameters the object route does not declare.
    BOOST_TEST(isInvalidRequest(h.overview(token, "?page=1")));
    BOOST_TEST(isInvalidRequest(h.overview(token, "?sort_by=created_at")));
    BOOST_TEST(isInvalidRequest(h.overview(token, "?nonsense=1")));
}

BOOST_AUTO_TEST_CASE(epoch_at_upper_bound_and_well_formed_slug_are_200)
{
    Harness h;
    const std::string token = h.login("admin");

    // At the 4,000,000,000 epoch cap: from == to is a valid zero-length window
    // (span 0), accepted with a zero-state 200 (review item 2 boundary).
    const auto at_bound =
        h.overview(token, "?from=4000000000&to=4000000000&bucket=day");
    BOOST_REQUIRE_EQUAL(at_bound.result_int(), 200);
    BOOST_TEST(at_bound.body().find("\"totals\":{") != std::string::npos);

    // A well-formed but non-existent slug (and link_id) still returns the 200
    // zero-state — the grammar check must not conflate "invalid" with "absent"
    // (review item 3).
    const auto nonexistent =
        h.overview(token,
                   "?from=1700000000&to=1700003600&bucket=hour"
                   "&slug=valid-but-absent-slug&link_id=valid-but-absent-id");
    BOOST_REQUIRE_EQUAL(nonexistent.result_int(), 200);
    BOOST_TEST(nonexistent.body().find("\"redirects\":0") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(anonymous_and_bad_host_are_401)
{
    Harness h;
    // Anonymous (no cookie).
    auto anon =
        Harness::req(bhttp::verb::get, "/admin/api/v1/analytics/overview");
    const auto anon_res = h.dispatch(anon);
    BOOST_REQUIRE_EQUAL(anon_res.result_int(), 401);
    BOOST_TEST(anon_res.body().find("\"code\":\"not_authenticated\"")
               != std::string::npos);

    // A valid session but a rebinding Host is refused with the same 401 (a
    // refused Host must not become a different oracle).
    const std::string token = h.login("admin");
    const auto bad_host = h.overview(token, "", "evil.example.com:9000");
    BOOST_REQUIRE_EQUAL(bad_host.result_int(), 401);
    BOOST_TEST(bad_host.body().find("\"code\":\"not_authenticated\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(read_only_session_gets_same_body_as_admin)
{
    Harness h;
    const std::string slug = "ovw-13-ro";
    analyticsClickRepository().InsertBatch(
        {clickAt(1'700'000'050, slug, 301), clickAt(1'700'000'060, slug, 404)});
    const std::string query =
        "?from=1700000000&to=1700003600&bucket=hour&slug=" + slug;

    const std::string admin_token = h.login("admin");
    const std::string viewer_token = h.login("viewer");
    const auto admin_res = h.overview(admin_token, query);
    const auto viewer_res = h.overview(viewer_token, query);

    BOOST_REQUIRE_EQUAL(admin_res.result_int(), 200);
    BOOST_REQUIRE_EQUAL(viewer_res.result_int(), 200);
    // The read command is role-insensitive: identical bodies for both roles.
    BOOST_TEST(admin_res.body() == viewer_res.body());
    BOOST_TEST(viewer_res.body().find("\"redirects\":2") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(non_utc_timezone_is_accepted_and_does_not_shift_buckets)
{
    Harness h;
    const std::string slug = "ovw-13-tz";
    analyticsClickRepository().InsertBatch({clickAt(1'700'000'500, slug, 302)});
    const std::string token = h.login("admin");
    const std::string base =
        "?from=1700000000&to=1700007200&bucket=hour&slug=" + slug;

    const auto without_tz = h.overview(token, base);
    const auto with_tz = h.overview(token, base + "&timezone=America/New_York");
    BOOST_REQUIRE_EQUAL(without_tz.result_int(), 200);
    BOOST_REQUIRE_EQUAL(with_tz.result_int(), 200);
    // Bucketing stays UTC: the serialized series (bucket_start values) is byte
    // identical with and without the non-UTC timezone.
    BOOST_TEST(without_tz.body() == with_tz.body());
}

BOOST_AUTO_TEST_CASE(per_session_rate_limit_returns_429_with_retry_after)
{
    Harness h {1};  // one list/object request per 60s window
    const std::string token = h.login("admin");

    const auto first = h.overview(token, "");
    BOOST_REQUIRE_EQUAL(first.result_int(), 200);

    const auto second = h.overview(token, "");
    BOOST_REQUIRE_EQUAL(second.result_int(), 429);
    BOOST_TEST(second.body().find("\"code\":\"rate_limited\"")
               != std::string::npos);
    const auto retry_after = second[bhttp::field::retry_after];
    BOOST_REQUIRE(!retry_after.empty());
    const int retry =
        std::stoi(std::string(retry_after.data(), retry_after.size()));
    BOOST_TEST(retry >= 1);
    BOOST_TEST(retry <= 60);  // never larger than the window
}

BOOST_AUTO_TEST_CASE(security_headers_on_success_and_error)
{
    Harness h;
    const std::string token = h.login("admin");

    const auto ok = h.overview(token, "");
    BOOST_REQUIRE_EQUAL(ok.result_int(), 200);
    BOOST_TEST(ok[bhttp::field::cache_control] == "no-store");
    BOOST_TEST(ok["X-Content-Type-Options"] == "nosniff");
    BOOST_TEST(ok["X-Frame-Options"] == "DENY");
    BOOST_TEST(!ok["X-Request-Id"].empty());

    const auto bad = h.overview(token, "?from=1");  // to missing -> 400
    BOOST_REQUIRE_EQUAL(bad.result_int(), 400);
    BOOST_TEST(bad[bhttp::field::cache_control] == "no-store");
    BOOST_TEST(bad["X-Content-Type-Options"] == "nosniff");
    BOOST_TEST(bad["X-Frame-Options"] == "DENY");
    BOOST_TEST(!bad["X-Request-Id"].empty());
}
