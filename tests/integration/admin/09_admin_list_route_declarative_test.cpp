#define BOOST_TEST_MODULE admin_list_route_declarative_test
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/admin/query/sort_spec.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"

// Test type: integration (the generic list adapter driven directly, no auth
// stack).
// Scenario: the accepted query-parameter set is per route = pagination + sort +
// that route's declared filters (+ time-range keys when enabled); ANY other
// name, including a shared-vocabulary filter the route does not declare, is 400
// (review follow-up items 1/3). The built-in url-pairs route rejects the
// identity-side and time-range parameters it does not declare; a second
// test-only route with a different filter set proves the adapter is generic
// (declared filters forwarded; an undeclared shared-vocabulary filter
// rejected). Boundaries:
// visitor_profile_id/fingerprint_id/ip_id/referrer_domain/risk_level/
// from/timezone on url-pairs; status (declared) vs tag (undeclared) on the
// test-only route; tag declared on url-pairs.
// On failure first check: AdminCommandEndpoints::runListRoute (acceptedParams)
// and urlPairsListRoute in admin_command_endpoints.cpp / admin_list_route.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

commands::CallerContext admin_caller()
{
    commands::CallerContext caller;
    caller.principal = "test";
    caller.control_set = ControlSet::Admin;
    caller.transport = "admin";
    return caller;
}

struct Harness
{
    ServerConfig config;
    app::LinkBackendHandle backend;
    std::shared_ptr<SystemClock> clock = std::make_shared<SystemClock>();
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminCommandEndpoints> endpoints;

    Harness()
    {
        // Disable the per-session list throttle for this param-acceptance test.
        config.admin.admin_list_rate_limit = 0;
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(
                config, backend, composition::CommandRuntimeOptions {}));
        endpoints.emplace(
            composition::shareRegistry(runtime), config.admin, clock);

        // A second, non-url-pairs route with a DIFFERENT filter set: only
        // status and q are accepted, and short_code/target_domain are NOT
        // folded into q (they are undeclared here).
        admin::AdminListRoute test_route;
        test_route.method = bhttp::verb::get;
        test_route.path = "/admin/api/v1/test-list";
        test_route.command = "link.list";
        test_route.sort_allowlist = admin::linkListSortFields();
        test_route.filters = {
            {"status", "status", false},
            {"q", "q", false},
        };
        endpoints->registerListRoute(test_route);
    }

    int status(const std::string& path_with_query)
    {
        bhttp::request<bhttp::string_body> r {
            bhttp::verb::get, path_with_query, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        const std::optional<http::BeastResponse> res =
            endpoints->dispatch(r, config, false, admin_caller(), "session-1");
        BOOST_REQUIRE(res.has_value());
        return res->result_int();
    }
};

}  // namespace

// The built-in url-pairs route declares no identity-side or time-range
// parameters, so each is rejected exactly like an unknown parameter.
BOOST_AUTO_TEST_CASE(url_pairs_rejects_undeclared_parameters)
{
    Harness h;
    for (const char* query : {"?visitor_profile_id=vp-1",
                              "?fingerprint_id=fp-1",
                              "?ip_id=ip-1",
                              "?referrer_domain=ref.example",
                              "?risk_level=high",
                              "?from=1000&to=2000",
                              "?timezone=UTC"})
    {
        BOOST_TEST(
            h.status(std::string("/admin/api/v1/url-pairs") + query) == 400,
            query);
    }
}

// The url-pairs route DOES declare status, tag, campaign, q, short_code,
// target_domain, so each is accepted.
BOOST_AUTO_TEST_CASE(url_pairs_accepts_declared_filters)
{
    Harness h;
    for (const char* query : {"?status=all",
                              "?tag=promo",
                              "?campaign=spring",
                              "?q=needle",
                              "?short_code=abc",
                              "?target_domain=example.com"})
    {
        BOOST_TEST(
            h.status(std::string("/admin/api/v1/url-pairs") + query) == 200,
            query);
    }
}

// The second route declares only status and q: status is accepted, but tag -
// a shared-vocabulary filter the route does NOT declare - is rejected, proving
// acceptance is route configuration, not a global vocabulary.
BOOST_AUTO_TEST_CASE(second_route_has_its_own_accepted_set)
{
    Harness h;
    BOOST_TEST(h.status("/admin/api/v1/test-list?status=all") == 200);
    BOOST_TEST(h.status("/admin/api/v1/test-list?q=needle") == 200);
    BOOST_TEST(h.status("/admin/api/v1/test-list?tag=promo") == 400);
    BOOST_TEST(h.status("/admin/api/v1/test-list?short_code=abc") == 400);
    // The same tag filter IS accepted on url-pairs, which declares it.
    BOOST_TEST(h.status("/admin/api/v1/url-pairs?tag=promo") == 200);
}
