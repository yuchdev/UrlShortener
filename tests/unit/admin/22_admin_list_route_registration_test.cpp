#define BOOST_TEST_MODULE admin_list_route_registration_test
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>

#include <boost/beast/http/verb.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (registration-time validation of declarative LIST route
// descriptors; the object-route counterpart lives in
// 19_admin_object_route_test). Scenario: registerListRoute fails fast (throws
// std::invalid_argument) on a malformed descriptor - a filter with an empty
// mapped arg, two filters sharing a param, a time-range route with an empty
// time-range arg name, and a method+path already registered on either route
// table (list-vs-list and list-vs-object). A well-formed descriptor registers
// without throwing. Boundaries: empty arg; duplicate param; empty
// from/to/bucket arg; duplicate method+path across both tables. On failure
// first check: AdminCommandEndpoints::registerListRoute / requireUniqueRoute in
// admin_command_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

commands::CommandDescriptor echoDescriptor(const std::string& name)
{
    commands::CommandDescriptor d;
    d.name = name;
    d.summary = "list echo";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    d.handler = [](commands::CommandContext&, const commands::ArgsView&)
    {
        commands::CommandResult r;
        r.result_json = "{\"items\":[],\"total\":0,\"offset\":0,\"limit\":50}";
        return r;
    };
    return d;
}

admin::AdminListRoute baseRoute(const std::string& path,
                                const std::string& command)
{
    admin::AdminListRoute r;
    r.method = bhttp::verb::get;
    r.path = path;
    r.command = command;
    return r;
}

struct Fixture
{
    std::shared_ptr<commands::CommandRegistry> registry =
        std::make_shared<commands::CommandRegistry>();
    ServerConfig config;
    std::shared_ptr<ManualClock> clock =
        std::make_shared<ManualClock>(
            std::chrono::system_clock::from_time_t(1'700'000'000));

    Fixture()
    {
        registry->add(echoDescriptor("test.list_a"));
        registry->add(echoDescriptor("test.list_b"));
    }

    admin::AdminCommandEndpoints endpoints()
    {
        return admin::AdminCommandEndpoints {registry, config.admin, clock};
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(well_formed_list_route_registers)
{
    Fixture f;
    auto ep = f.endpoints();
    admin::AdminListRoute r = baseRoute("/admin/api/v1/test/a", "test.list_a");
    r.filters = {{"status", "status", false}};
    BOOST_CHECK_NO_THROW(ep.registerListRoute(r));
}

BOOST_AUTO_TEST_CASE(list_registration_rejects_empty_arg)
{
    Fixture f;
    auto ep = f.endpoints();
    admin::AdminListRoute r = baseRoute("/admin/api/v1/test/a", "test.list_a");
    r.filters = {{"status", "", false}};  // empty mapped arg
    BOOST_CHECK_THROW(ep.registerListRoute(r), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(list_registration_rejects_duplicate_param)
{
    Fixture f;
    auto ep = f.endpoints();
    admin::AdminListRoute r = baseRoute("/admin/api/v1/test/a", "test.list_a");
    r.filters = {{"status", "status", false}, {"status", "other", false}};
    BOOST_CHECK_THROW(ep.registerListRoute(r), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(list_registration_rejects_time_range_with_empty_arg)
{
    Fixture f;
    auto ep = f.endpoints();
    admin::AdminListRoute r = baseRoute("/admin/api/v1/test/a", "test.list_a");
    r.accepts_time_range = true;
    r.from_arg = "";  // empty time-range arg name
    BOOST_CHECK_THROW(ep.registerListRoute(r), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(list_registration_rejects_duplicate_list_path)
{
    Fixture f;
    auto ep = f.endpoints();
    ep.registerListRoute(baseRoute("/admin/api/v1/test/dup", "test.list_a"));
    BOOST_CHECK_THROW(ep.registerListRoute(
                          baseRoute("/admin/api/v1/test/dup", "test.list_b")),
                      std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(list_registration_rejects_path_taken_by_object_route)
{
    Fixture f;
    auto ep = f.endpoints();
    admin::AdminObjectRoute obj;
    obj.method = bhttp::verb::get;
    obj.path = "/admin/api/v1/test/shared";
    obj.command = "test.list_a";
    ep.registerObjectRoute(obj);
    // The same method+path as a list route must be refused across both tables.
    BOOST_CHECK_THROW(ep.registerListRoute(baseRoute(
                          "/admin/api/v1/test/shared", "test.list_b")),
                      std::invalid_argument);
}

// D1 "impossible by construction": a list route that declares a filter param
// the shared AdminFilter parser cannot supply (not in adminFilterNames) must be
// refused at registration, so the historical silent-drop bug (the translator's
// adminFilterValue returns nullptr and the arg never reaches the command) can
// never recur.
BOOST_AUTO_TEST_CASE(list_registration_rejects_filter_without_parser_support)
{
    Fixture f;
    auto ep = f.endpoints();
    admin::AdminListRoute r = baseRoute("/admin/api/v1/test/a", "test.list_a");
    r.filters = {{"not_a_real_filter", "not_a_real_filter", false}};
    BOOST_CHECK_THROW(ep.registerListRoute(r), std::invalid_argument);
}

// The `provider` filter is a recognized AdminFilter vocabulary name, so a route
// declaring it registers cleanly (regression pin for the D1 fix: before it, the
// fingerprints route's `provider` filter was silently dropped at request time).
BOOST_AUTO_TEST_CASE(list_registration_accepts_provider_filter)
{
    Fixture f;
    auto ep = f.endpoints();
    admin::AdminListRoute r = baseRoute("/admin/api/v1/test/a", "test.list_a");
    r.filters = {{"provider", "provider", false}};
    BOOST_CHECK_NO_THROW(ep.registerListRoute(r));
}
