#define BOOST_TEST_MODULE admin_route_registry_coverage
#include <set>
#include <string>

#include <boost/beast/http/verb.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/admin/http/admin_route_registry.hpp"

// Test type: unit (admin route-metadata drift guard, documentation fact-check).
// Scenario: AdminRouteRegistry::routes() is the canonical admin route metadata
//   (used to generate admin API docs). It must list every route the admin
//   endpoints actually register — a route registered but missing from the
//   metadata silently drifts the docs. The export POST routes and GET /settings
//   had drifted out; this pins them and compares the declarative route
//   factories (the enumerable registered routes) against the metadata so it
//   cannot recur.
// Boundaries: every exact-path declarative route factory is present; the three
//   export submit routes, the GET /exports/{id} result read, and GET /settings
//   are present; a factory route absent from the metadata fails the test.
// On failure first check: AdminRouteRegistry::routes() in
//   src/admin/http/admin_route_registry.cpp vs the route factories in
//   src/admin/http/admin_list_route.cpp.

using namespace url_shortener::admin;
namespace bhttp = boost::beast::http;

namespace
{
std::set<std::string> registryKeys()
{
    std::set<std::string> keys;
    for (const AdminRouteEntry& e : AdminRouteRegistry::routes()) {
        keys.insert(e.method + " " + e.path_pattern);
    }
    return keys;
}

template<typename Route>
std::string keyOf(const Route& r)
{
    const auto method = bhttp::to_string(r.method);
    return std::string(method.data(), method.size()) + " " + r.path;
}
}  // namespace

// Every exact-path declarative route factory the admin endpoints register must
// have a matching metadata entry. Template routes ({slug}/{id}) are compared
// separately via explicit literals below to avoid token-spelling coupling.
BOOST_AUTO_TEST_CASE(exact_path_factories_are_all_in_the_registry)
{
    const std::set<std::string> keys = registryKeys();

    // One entry per exact-path (no `{...}` token) declarative route factory.
    const std::string expected[] = {
        keyOf(urlPairsListRoute()),
        keyOf(analyticsOverviewObjectRoute()),
        keyOf(analyticsLinksListRoute()),
        keyOf(consoleUsersListRoute()),
        keyOf(consoleUsersCreateRoute()),
        keyOf(visitorProfilesListRoute()),
        keyOf(fingerprintsListRoute()),
        keyOf(ipsListRoute()),
        keyOf(exportAnalyticsJobRoute()),
        keyOf(exportUrlPairsJobRoute()),
        keyOf(exportRedirectEventsJobRoute()),
        keyOf(settingsObjectRoute()),
    };
    for (const std::string& k : expected) {
        BOOST_CHECK_MESSAGE(
            keys.count(k) == 1u,
            "registered route missing from AdminRouteRegistry: " + k);
    }
}

// The five routes that had drifted out of the metadata (export submit ×3, the
// D3-gated result read, and Settings): pin them explicitly, including the
// `GET /exports/{id}` read which has no route factory (handled in dispatch).
BOOST_AUTO_TEST_CASE(export_and_settings_routes_are_documented)
{
    const std::set<std::string> keys = registryKeys();
    BOOST_TEST(keys.count("POST /admin/api/v1/exports/analytics") == 1u);
    BOOST_TEST(keys.count("POST /admin/api/v1/exports/url-pairs") == 1u);
    BOOST_TEST(keys.count("POST /admin/api/v1/exports/redirect-events") == 1u);
    BOOST_TEST(keys.count("GET /admin/api/v1/exports/{id}") == 1u);
    BOOST_TEST(keys.count("GET /admin/api/v1/settings") == 1u);
}
