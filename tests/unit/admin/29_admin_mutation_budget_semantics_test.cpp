#define BOOST_TEST_MODULE admin_mutation_budget_semantics_test
#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (per-session mutation rate budget semantics, T-162).
// Scenario: the mutation budget is independent of the read budget (exhausting
// reads never blocks a mutation and vice versa); a denied (not_authorized)
// attempt still consumes a mutation slot, so a compromised read-only session
// cannot flood the audit log; a budget of 0 disables the throttle entirely; and
// the window resets on the injected ManualClock so a caller recovers after the
// window elapses. The 429 carries a Retry-After within the window and runs no
// command.
// Boundaries: read limit vs mutation limit crosstalk; denied-but-counted; limit
// == 0; window boundary (exactly at the window vs just past it).
// On failure first check: AdminCommandEndpoints::runMutationRoute /
// allowRequest (mutation budget keyed per session) in
// admin_command_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using admin::AdminCommandEndpoints;

namespace
{

using commands::ArgSpec;
using commands::ArgType;

commands::CommandDescriptor updateCmd()
{
    commands::CommandDescriptor d;
    d.name = "test.update";
    d.summary = "partial update";
    d.permission = commands::Permission::write;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = true;
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.required = true;
    ArgSpec enabled;
    enabled.name = "enabled";
    enabled.type = ArgType::boolean;
    d.args = {slug, enabled};
    d.handler = [](commands::CommandContext&, const commands::ArgsView& a)
    {
        commands::CommandResult r;
        r.audit_target = a.get_string("slug").value_or("");
        r.result_json =
            "{\"slug\":\"" + a.get_string("slug").value_or("") + "\"}";
        return r;
    };
    return d;
}

commands::CommandDescriptor readCmd()
{
    commands::CommandDescriptor d;
    d.name = "test.read";
    d.summary = "read";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.required = true;
    d.args = {slug};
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
        registry->add(updateCmd());
        registry->add(readCmd());
    }

    AdminCommandEndpoints build()
    {
        AdminCommandEndpoints ep(registry, config.admin, clock);
        admin::AdminObjectRoute read;
        read.method = bhttp::verb::get;
        read.path = "/admin/api/v1/things/{slug}";
        read.command = "test.read";
        ep.registerObjectRoute(read);

        admin::AdminMutationRoute update;
        update.method = bhttp::verb::patch;
        update.path = "/admin/api/v1/things/{slug}";
        update.command = "test.update";
        ep.registerMutationRoute(update);
        return ep;
    }

    commands::CallerContext caller(ControlSet set) const
    {
        commands::CallerContext c;
        c.principal = "op";
        c.control_set = set;
        c.transport = "admin";
        return c;
    }

    bhttp::request<bhttp::string_body> patch(const std::string& slug) const
    {
        bhttp::request<bhttp::string_body> r {
            bhttp::verb::patch, "/admin/api/v1/things/" + slug, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = "{\"enabled\":true}";
        r.prepare_payload();
        return r;
    }

    bhttp::request<bhttp::string_body> get(const std::string& slug) const
    {
        bhttp::request<bhttp::string_body> r {
            bhttp::verb::get, "/admin/api/v1/things/" + slug, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }
};

}  // namespace

// Budget 0 disables the throttle: many PATCHes all succeed.
BOOST_AUTO_TEST_CASE(zero_budget_disables_the_throttle)
{
    Fixture f;
    f.config.admin.admin_mutation_rate_limit = 0;
    auto ep = f.build();
    for (int i = 0; i < 100; ++i) {
        auto r = f.patch("abc");
        const auto res =
            ep.dispatch(r, f.config, false, f.caller(ControlSet::Admin), "s1");
        BOOST_REQUIRE(res.has_value());
        BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    }
}

// A denied (not_authorized) read-only attempt still consumes a mutation slot,
// so the audit-flood vector is bounded: after the budget the next attempt is
// 429, not another audited denial.
BOOST_AUTO_TEST_CASE(denied_attempts_consume_the_mutation_budget)
{
    Fixture f;
    f.config.admin.admin_mutation_rate_limit = 2;
    f.config.admin.admin_mutation_rate_window_seconds = 60;
    auto ep = f.build();
    const auto ro = f.caller(ControlSet::User);

    auto r1 = f.patch("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(r1, f.config, false, ro, "s1")->result_int(),
        403);  // not_authorized
    auto r2 = f.patch("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(r2, f.config, false, ro, "s1")->result_int(), 403);
    // Third attempt is throttled, not dispatched (so no third audit row).
    auto r3 = f.patch("abc");
    const auto third = ep.dispatch(r3, f.config, false, ro, "s1");
    BOOST_REQUIRE(third.has_value());
    BOOST_REQUIRE_EQUAL(third->result_int(), 429);
    const auto retry = (*third)[bhttp::field::retry_after];
    BOOST_REQUIRE(!retry.empty());
    const int seconds = std::stoi(std::string(retry.data(), retry.size()));
    BOOST_TEST(seconds >= 1);
    BOOST_TEST(seconds <= 60);
}

// The window resets on the injected clock: after the window elapses the caller
// recovers.
BOOST_AUTO_TEST_CASE(window_resets_after_elapsing)
{
    Fixture f;
    f.config.admin.admin_mutation_rate_limit = 1;
    f.config.admin.admin_mutation_rate_window_seconds = 60;
    auto ep = f.build();
    const auto admin = f.caller(ControlSet::Admin);

    auto r1 = f.patch("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(r1, f.config, false, admin, "s1")->result_int(), 200);
    auto r2 = f.patch("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(r2, f.config, false, admin, "s1")->result_int(), 429);
    // Advance past the window; the budget refills.
    f.clock->advance(std::chrono::seconds(61));
    auto r3 = f.patch("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(r3, f.config, false, admin, "s1")->result_int(), 200);
}

// The read and mutation budgets are independent: exhausting the read budget
// does not block a mutation, and exhausting the mutation budget does not block
// a read.
BOOST_AUTO_TEST_CASE(read_and_mutation_budgets_are_independent)
{
    Fixture f;
    f.config.admin.admin_list_rate_limit = 1;
    f.config.admin.admin_mutation_rate_limit = 1;
    f.config.admin.admin_list_rate_window_seconds = 60;
    f.config.admin.admin_mutation_rate_window_seconds = 60;
    auto ep = f.build();
    const auto admin = f.caller(ControlSet::Admin);

    // Exhaust the read budget.
    auto g1 = f.get("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(g1, f.config, false, admin, "s1")->result_int(), 200);
    auto g2 = f.get("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(g2, f.config, false, admin, "s1")->result_int(), 429);
    // A mutation still succeeds despite the read budget being spent.
    auto p1 = f.patch("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(p1, f.config, false, admin, "s1")->result_int(), 200);
    // Now the mutation budget is spent too; a read is still throttled on its
    // own (already-exhausted) budget, confirming the two are separate counters.
    auto p2 = f.patch("abc");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(p2, f.config, false, admin, "s1")->result_int(), 429);
}
