#define BOOST_TEST_MODULE admin_identity_rate_budget_test
#include <chrono>
#include <memory>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (the identity rate class, Task 05.0 T-178).
// Scenario: with the identity budget set to 1, a second identity read in the
//   window is 429 rate_limited with Retry-After and runs no command, while a
//   non-identity read on the SAME session still succeeds (the identity budget
//   is a separate bucket from the generic read budget). The limiter key is the
//   session id, so a second session's identity read is unaffected.
// Boundaries: identity budget of exactly 1; same session vs a second session;
//   identity route vs non-identity route.
// On failure first check: AdminCommandEndpoints::runListRoute/runObjectRoute
//   step 0 (identity_limiter_ selection by route.identity) and applyRateLimit.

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
        registry->add(readCmd("id.read"));
        registry->add(readCmd("plain.read"));
        // Tighter identity budget than the generic read budget (default 120).
        config.admin.admin_identity_rate_limit = 1;
        config.admin.admin_identity_rate_window_seconds = 60;
        config.admin.admin_list_rate_limit = 120;
        config.admin.admin_list_rate_window_seconds = 60;
    }

    AdminCommandEndpoints build()
    {
        AdminCommandEndpoints ep(registry, config.admin, clock);

        // An identity read route (uses the tighter identity budget).
        admin::AdminObjectRoute id_route;
        id_route.method = bhttp::verb::get;
        id_route.path = "/admin/api/v1/id-thing";
        id_route.command = "id.read";
        id_route.identity = true;
        id_route.identity_target_type = "visitor";
        ep.registerObjectRoute(id_route);

        // A non-identity read route (uses the generic read budget).
        admin::AdminObjectRoute plain_route;
        plain_route.method = bhttp::verb::get;
        plain_route.path = "/admin/api/v1/plain-thing";
        plain_route.command = "plain.read";
        ep.registerObjectRoute(plain_route);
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

    bhttp::request<bhttp::string_body> req(const std::string& target) const
    {
        bhttp::request<bhttp::string_body> r {bhttp::verb::get, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(second_identity_read_is_429_with_retry_after)
{
    Fixture f;
    auto ep = f.build();

    // First identity read on session s1: within the budget of 1.
    auto r1 = f.req("/admin/api/v1/id-thing");
    const auto res1 = ep.dispatch(r1, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res1.has_value());
    BOOST_TEST(res1->result_int() == 200);

    // Second identity read on the SAME session: over the identity budget -> 429
    // with a Retry-After header, and the command did not run.
    auto r2 = f.req("/admin/api/v1/id-thing");
    const auto res2 = ep.dispatch(r2, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res2.has_value());
    BOOST_REQUIRE_EQUAL(res2->result_int(), 429);
    BOOST_TEST(res2->body().find("rate_limited") != std::string::npos);
    BOOST_TEST(!std::string((*res2)[bhttp::field::retry_after]).empty());
}

BOOST_AUTO_TEST_CASE(non_identity_read_on_same_session_still_succeeds)
{
    Fixture f;
    auto ep = f.build();

    // Exhaust the identity budget on s1.
    auto r1 = f.req("/admin/api/v1/id-thing");
    BOOST_TEST(ep.dispatch(r1, f.config, false, f.admin(), "s1")->result_int()
               == 200);
    auto r2 = f.req("/admin/api/v1/id-thing");
    BOOST_TEST(ep.dispatch(r2, f.config, false, f.admin(), "s1")->result_int()
               == 429);

    // A non-identity read on the SAME session is unaffected (separate budget).
    auto r3 = f.req("/admin/api/v1/plain-thing");
    const auto res3 = ep.dispatch(r3, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res3.has_value());
    BOOST_TEST(res3->result_int() == 200);
}

BOOST_AUTO_TEST_CASE(identity_budget_is_keyed_on_session_id)
{
    Fixture f;
    auto ep = f.build();

    // Exhaust s1's identity budget.
    auto r1 = f.req("/admin/api/v1/id-thing");
    BOOST_TEST(ep.dispatch(r1, f.config, false, f.admin(), "s1")->result_int()
               == 200);
    auto r2 = f.req("/admin/api/v1/id-thing");
    BOOST_TEST(ep.dispatch(r2, f.config, false, f.admin(), "s1")->result_int()
               == 429);

    // A DIFFERENT session has its own bucket: its first identity read succeeds.
    auto r3 = f.req("/admin/api/v1/id-thing");
    const auto res3 = ep.dispatch(r3, f.config, false, f.admin(), "s2");
    BOOST_REQUIRE(res3.has_value());
    BOOST_TEST(res3->result_int() == 200);
}
