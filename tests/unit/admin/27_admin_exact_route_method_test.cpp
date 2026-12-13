#define BOOST_TEST_MODULE admin_exact_route_method_test
#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (uniform method handling across EXACT admin routes, Task
// 04.0/02 ruling c).
// Scenario: a wrong method on a known EXACT admin path answers 405 + Allow (it
// previously fell through to 404, which only template shapes avoided); a wrong
// method on a template path also answers 405 + Allow; an unregistered path
// still yields std::nullopt (the router's 404). Boundaries: POST on a GET-only
// exact path; DELETE on a GET+PATCH template path; POST on an unregistered
// path. On failure first check: AdminCommandEndpoints::dispatch in
// admin_command_endpoints.cpp (the exact-route allowlist collection).

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using admin::AdminCommandEndpoints;

namespace
{

commands::CommandDescriptor readCmd(const char* name)
{
    commands::CommandDescriptor d;
    d.name = name;
    d.summary = "read";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    d.handler = [](commands::CommandContext&, const commands::ArgsView&)
    {
        commands::CommandResult r;
        r.result_json = "{\"ok\":true}";
        return r;
    };
    return d;
}

commands::CommandDescriptor writeCmd(const char* name)
{
    commands::CommandDescriptor d = readCmd(name);
    d.permission = commands::Permission::write;
    d.mutating = true;
    return d;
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
        registry->add(readCmd("test.exact"));
        registry->add(readCmd("test.get"));
        registry->add(writeCmd("test.update"));
    }

    AdminCommandEndpoints build()
    {
        AdminCommandEndpoints ep(registry, config.admin, clock);
        admin::AdminObjectRoute exact;
        exact.method = bhttp::verb::get;
        exact.path = "/admin/api/v1/things";
        exact.command = "test.exact";
        ep.registerObjectRoute(exact);

        admin::AdminObjectRoute detail;
        detail.method = bhttp::verb::get;
        detail.path = "/admin/api/v1/things/{slug}";
        detail.command = "test.get";
        ep.registerObjectRoute(detail);

        admin::AdminMutationRoute update;
        update.method = bhttp::verb::patch;
        update.path = "/admin/api/v1/things/{slug}";
        update.command = "test.update";
        ep.registerMutationRoute(update);
        return ep;
    }

    commands::CallerContext admin() const
    {
        commands::CallerContext c;
        c.principal = "op";
        c.control_set = ControlSet::Admin;
        c.transport = "admin";
        return c;
    }

    bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                           const std::string& target) const
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(wrong_method_on_exact_path_is_405_with_allow)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::post, "/admin/api/v1/things");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 405);
    const auto allow = (*res)[bhttp::field::allow];
    BOOST_TEST(std::string(allow) == "GET");
}

BOOST_AUTO_TEST_CASE(wrong_method_on_template_path_is_405_with_allow)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::delete_, "/admin/api/v1/things/abc");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 405);
    const std::string allow = std::string((*res)[bhttp::field::allow]);
    BOOST_TEST(allow.find("GET") != std::string::npos);
    BOOST_TEST(allow.find("PATCH") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(unregistered_path_falls_through_to_404)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::post, "/admin/api/v1/unknown");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_TEST(!res.has_value());
}

BOOST_AUTO_TEST_CASE(correct_method_on_exact_path_still_runs)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::get, "/admin/api/v1/things");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_TEST(res->result_int() == 200);
}
