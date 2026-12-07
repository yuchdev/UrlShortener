#define BOOST_TEST_MODULE admin_public_isolation_test
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include <boost/beast/http.hpp>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/router.hpp"
#include "url_shortener/http/router_builder.hpp"

// Test type: unit (public-surface isolation; ADR 0004 §1/§3, threat model
//   T-141/R13).
// Scenario: the PUBLIC application listener and the PUBLIC (no-admin-options)
//   command runtime carry nothing admin. The admin console is reachable only
//   over the dedicated loopback admin listener + the admin-option runtime.
// Boundaries: route-level - no `/admin*` pattern in the public RouteRegistry,
//   and a public dispatch of `/admin/api/v1/auth/me` never yields admin
//   identity; registry-level - the public registry has no `auth.me` descriptor,
//   while the admin-option registry does (proving the guard is not vacuous).
// On failure first check: did `RouterBuilder::buildApplicationRouter` gain an
//   `/admin` route, or did `build_command_runtime` register the admin
//   descriptors when `CommandRuntimeOptions::admin` was NOT set
//   (command_runtime.cpp)?

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

// Builds a command runtime from the shared composition root; `with_admin`
// selects whether the admin option bundle (which registers the admin command
// descriptors, contract C11) is present. `auth.me` registration dereferences no
// service, so a default (null-pointer) AdminRuntimeServices is sufficient to
// prove the admin side registers the descriptor.
composition::CommandRuntime build_runtime(bool with_admin)
{
    ServerConfig config;
    app::LinkBackendHandle backend;
    composition::CommandRuntimeOptions opts;
    if (with_admin) {
        opts.admin = admin::AdminRuntimeServices {};
    }
    return composition::build_command_runtime(config, backend, opts);
}

}  // namespace

// R13 (route-level): the public RouteRegistry/router exposes no `/admin` route.
BOOST_AUTO_TEST_CASE(public_router_has_no_admin_route)
{
    const http::Router router = http::RouterBuilder::buildApplicationRouter();
    const std::vector<http::RouteEntryView> routes = router.routes();
    BOOST_REQUIRE(!routes.empty());

    for (const http::RouteEntryView& entry : routes) {
        const bool is_admin = entry.path_pattern == "/admin"
            || entry.path_pattern.rfind("/admin/", 0) == 0;
        BOOST_TEST(!is_admin,
                   "public router exposes an admin route: "
                       << entry.method << " " << entry.path_pattern
                       << " (" << entry.route_label << ") - R13 violation");
    }
}

// R13 (route-level, behavioural): a public dispatch of an admin API path is
// never served as an admin surface - no session identity, no csrf_token, and it
// is not a 200 admin response. It may only fall into the generic/not-found
// terminal (the public router has its own fallback, never the admin handlers).
BOOST_AUTO_TEST_CASE(public_dispatch_of_admin_path_yields_no_admin_content)
{
    const http::Router router = http::RouterBuilder::buildApplicationRouter();
    ServerConfig config;

    bhttp::request<bhttp::string_body> req {
        bhttp::verb::get, "/admin/api/v1/auth/me", 11};
    req.set(bhttp::field::host, "127.0.0.1:8000");
    const auto res = router.dispatch(req, config, false, std::nullopt);

    // Not an admin identity payload under any status.
    BOOST_TEST(res.body().find("csrf_token") == std::string::npos);
    BOOST_TEST(res.body().find("console_users:manage") == std::string::npos);
    BOOST_TEST(res.body().find("\"permissions\"") == std::string::npos);
    // The public listener never answers an admin API path with a 200.
    BOOST_TEST(res.result_int() != 200);
}

// R13 (registry-level): the public (no-admin-options) runtime registry has no
// `auth.me` admin descriptor. The admin-option runtime does - proving the
// absence above is a real isolation boundary, not a vacuous pass.
BOOST_AUTO_TEST_CASE(public_registry_has_no_admin_descriptor)
{
    const composition::CommandRuntime public_runtime = build_runtime(false);
    BOOST_REQUIRE(public_runtime.registry != nullptr);
    BOOST_TEST(public_runtime.registry->find("auth.me") == nullptr,
               "public runtime registered the admin `auth.me` descriptor "
               "without CommandRuntimeOptions::admin - R13 violation");

    // Non-vacuity: the admin-option runtime DOES expose `auth.me`.
    const composition::CommandRuntime admin_runtime = build_runtime(true);
    BOOST_REQUIRE(admin_runtime.registry != nullptr);
    BOOST_TEST(admin_runtime.registry->find("auth.me") != nullptr,
               "admin runtime should register `auth.me` (test would otherwise "
               "pass vacuously)");

    // No descriptor in the public catalog is named in the admin auth group.
    for (const commands::CommandDescriptor* d :
         public_runtime.registry->list()) {
        BOOST_REQUIRE(d != nullptr);
        BOOST_TEST(d->name.rfind("auth.", 0) != 0,
                   "public catalog contains an auth.* command: " << d->name);
    }
}
