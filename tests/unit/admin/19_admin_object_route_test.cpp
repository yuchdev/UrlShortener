#define BOOST_TEST_MODULE admin_object_route_test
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
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (the generic single-object route adapter + registration
// validation + Retry-After on 429).
// Scenario: an object route returns the command's result object verbatim (200),
// rejects an undeclared parameter (400), 500s a non-object result body, accepts
// but does not forward `timezone`, forwards from/to/bucket/declared filters,
// and adds a Retry-After header on the per-session 429. Registration-time
// validation fails fast (throws) on an empty arg, a duplicate param, a
// time-range route with an empty time-range arg, and a duplicate method+path.
// Boundaries: non-object result body; undeclared param; timezone
// validated-only; rate-limit window of 1; the four bad descriptors. On failure
// first check: AdminCommandEndpoints::runObjectRoute / registerObjectRoute in
// admin_command_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

using commands::ArgSpec;
using commands::ArgType;

commands::CommandDescriptor objOk()
{
    commands::CommandDescriptor d;
    d.name = "test.obj_ok";
    d.summary = "returns an object";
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

commands::CommandDescriptor objBad()
{
    commands::CommandDescriptor d;
    d.name = "test.obj_bad";
    d.summary = "returns a non-object";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    d.handler = [](commands::CommandContext&, const commands::ArgsView&)
    {
        commands::CommandResult r;
        r.result_json = "[1,2,3]";  // not an object -> 500
        return r;
    };
    return d;
}

commands::CommandDescriptor objEcho()
{
    commands::CommandDescriptor d;
    d.name = "test.obj_echo";
    d.summary = "echoes the args it received";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    // NOTE: no `timezone` arg -> if the adapter forwarded timezone, validation
    // would reject it as unknown (400). Its absence proves timezone is not
    // forwarded.
    ArgSpec from;
    from.name = "from";
    from.type = ArgType::integer;
    ArgSpec to;
    to.name = "to";
    to.type = ArgType::integer;
    ArgSpec bucket;
    bucket.name = "bucket";
    bucket.type = ArgType::enumeration;
    bucket.enum_values = {"hour", "day", "week"};
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    d.args = {from, to, bucket, slug};
    d.handler = [](commands::CommandContext&, const commands::ArgsView& a)
    {
        commands::CommandResult r;
        std::string out = "{";
        out += "\"from\":" + std::to_string(a.get_int("from").value_or(-1));
        out += ",\"to\":" + std::to_string(a.get_int("to").value_or(-1));
        out += ",\"bucket\":\"" + a.get_string("bucket").value_or("") + "\"";
        out += ",\"slug\":\"" + a.get_string("slug").value_or("") + "\"";
        out += "}";
        r.result_json = out;
        return r;
    };
    return d;
}

admin::AdminObjectRoute route(const std::string& path, const std::string& cmd)
{
    admin::AdminObjectRoute r;
    r.method = bhttp::verb::get;
    r.path = path;
    r.command = cmd;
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
        registry->add(objOk());
        registry->add(objBad());
        registry->add(objEcho());
    }

    commands::CallerContext admin() const
    {
        commands::CallerContext c;
        c.principal = "op";
        c.control_set = ControlSet::Admin;
        c.transport = "admin";
        return c;
    }

    static bhttp::request<bhttp::string_body> req(const std::string& target)
    {
        bhttp::request<bhttp::string_body> r {bhttp::verb::get, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(object_route_returns_result_object_verbatim)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    ep.registerObjectRoute(route("/admin/api/v1/test/ok", "test.obj_ok"));

    auto r = Fixture::req("/admin/api/v1/test/ok");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body() == "{\"ok\":true}");
}

BOOST_AUTO_TEST_CASE(undeclared_parameter_is_400)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    ep.registerObjectRoute(route("/admin/api/v1/test/ok", "test.obj_ok"));

    auto r = Fixture::req("/admin/api/v1/test/ok?bogus=1");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
    BOOST_TEST(res->body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(non_object_result_body_is_500)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    ep.registerObjectRoute(route("/admin/api/v1/test/bad", "test.obj_bad"));

    auto r = Fixture::req("/admin/api/v1/test/bad");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 500);
    BOOST_TEST(res->body().find("\"code\":\"internal_error\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(time_range_forwarded_but_timezone_not)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminObjectRoute r = route("/admin/api/v1/test/tr", "test.obj_echo");
    r.filters = {{"slug", "slug"}};
    r.accepts_time_range = true;
    ep.registerObjectRoute(r);

    auto req = Fixture::req(
        "/admin/api/v1/test/"
        "tr?from=1000&to=2000&bucket=day&timezone=UTC&slug=abc");
    const auto res = ep.dispatch(req, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    // timezone was accepted (not an unknown-parameter 400) and NOT forwarded to
    // the command (which has no timezone arg), so the command succeeded.
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body().find("\"from\":1000") != std::string::npos);
    BOOST_TEST(res->body().find("\"to\":2000") != std::string::npos);
    BOOST_TEST(res->body().find("\"bucket\":\"day\"") != std::string::npos);
    BOOST_TEST(res->body().find("\"slug\":\"abc\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(rate_limit_429_carries_retry_after)
{
    Fixture f;
    f.config.admin.admin_list_rate_limit = 1;
    f.config.admin.admin_list_rate_window_seconds = 60;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    ep.registerObjectRoute(route("/admin/api/v1/test/ok", "test.obj_ok"));

    auto r1 = Fixture::req("/admin/api/v1/test/ok");
    const auto first = ep.dispatch(r1, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(first.has_value());
    BOOST_REQUIRE_EQUAL(first->result_int(), 200);

    auto r2 = Fixture::req("/admin/api/v1/test/ok");
    const auto second = ep.dispatch(r2, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(second.has_value());
    BOOST_REQUIRE_EQUAL(second->result_int(), 429);
    const auto header = (*second)[bhttp::field::retry_after];
    BOOST_REQUIRE(!header.empty());
    const int retry = std::stoi(std::string(header.data(), header.size()));
    BOOST_TEST(retry >= 1);
    BOOST_TEST(retry <= 60);
}

BOOST_AUTO_TEST_CASE(registration_rejects_empty_arg)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminObjectRoute r = route("/admin/api/v1/test/x", "test.obj_ok");
    r.filters = {{"slug", ""}};  // empty arg
    BOOST_CHECK_THROW(ep.registerObjectRoute(r), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(registration_rejects_duplicate_param)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminObjectRoute r = route("/admin/api/v1/test/x", "test.obj_ok");
    r.filters = {{"slug", "slug"}, {"slug", "other"}};  // duplicate param
    BOOST_CHECK_THROW(ep.registerObjectRoute(r), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(registration_rejects_time_range_with_empty_arg)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminObjectRoute r = route("/admin/api/v1/test/x", "test.obj_ok");
    r.accepts_time_range = true;
    r.bucket_arg = "";  // empty time-range arg
    BOOST_CHECK_THROW(ep.registerObjectRoute(r), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(registration_rejects_duplicate_method_and_path)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    ep.registerObjectRoute(route("/admin/api/v1/test/dup", "test.obj_ok"));
    // Same method+path again (even as the other route kind) must throw.
    admin::AdminListRoute list;
    list.method = bhttp::verb::get;
    list.path = "/admin/api/v1/test/dup";
    list.command = "link.list";
    BOOST_CHECK_THROW(ep.registerListRoute(list), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(builtin_overview_route_duplicate_is_rejected)
{
    Fixture f;
    admin::AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    // The constructor already registered the analytics overview object route;
    // re-registering its path must fail fast.
    BOOST_CHECK_THROW(
        ep.registerObjectRoute(admin::analyticsOverviewObjectRoute()),
        std::invalid_argument);
}
