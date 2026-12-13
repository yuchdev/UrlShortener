#define BOOST_TEST_MODULE admin_template_route_test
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

// Test type: unit (path-template route matching + the slug-decode boundary,
// T-157).
// Scenario: a template object/mutation route captures the single {slug}
// segment, percent-decodes it exactly once, and validates it as a slug before
// any command runs; exact routes win over templates; a trailing slash does not
// match; a known shape with a wrong method is 405 + Allow; a hostile slug is
// 400 invalid_request with no command; the path slug cannot be overridden by a
// query parameter of the same name. decodeSlugSegment is exercised directly
// over a hostile corpus. Boundaries: encoded separator / NUL / control /
// dot-segment / empty / over-long / too-short; exact vs template precedence;
// DELETE on a GET+PATCH shape; PATCH on the list path (no slug). On failure
// first check: AdminCommandEndpoints::dispatch /
// AdminCommandEndpoints::decodeSlugSegment in admin_command_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using admin::AdminCommandEndpoints;

namespace
{

using commands::ArgSpec;
using commands::ArgType;

commands::CommandDescriptor getCmd()
{
    commands::CommandDescriptor d;
    d.name = "test.get";
    d.summary = "returns the slug it was addressed by";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.required = true;
    d.args = {slug};
    d.handler = [](commands::CommandContext&, const commands::ArgsView& a)
    {
        commands::CommandResult r;
        r.result_json =
            "{\"slug\":\"" + a.get_string("slug").value_or("") + "\"}";
        return r;
    };
    return d;
}

commands::CommandDescriptor exactCmd()
{
    // An EXACT (non-template) object route at `/things` used to prove exact
    // routes take precedence over the `/things/{slug}` template.
    commands::CommandDescriptor d;
    d.name = "test.exact";
    d.summary = "the exact collection route";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    d.handler = [](commands::CommandContext&, const commands::ArgsView&)
    {
        commands::CommandResult r;
        r.result_json = "{\"exact\":true}";
        return r;
    };
    return d;
}

commands::CommandDescriptor updateCmd()
{
    commands::CommandDescriptor d;
    d.name = "test.update";
    d.summary = "updates the slug";
    d.permission = commands::Permission::write;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = true;
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.required = true;
    d.args = {slug};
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
        registry->add(getCmd());
        registry->add(exactCmd());
        registry->add(updateCmd());
    }

    AdminCommandEndpoints build()
    {
        AdminCommandEndpoints ep(registry, config.admin, clock);
        admin::AdminObjectRoute collection;
        collection.method = bhttp::verb::get;
        collection.path = "/admin/api/v1/things";
        collection.command = "test.exact";
        ep.registerObjectRoute(collection);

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

// --- decodeSlugSegment hostile corpus (no command ever runs) ----------------

BOOST_AUTO_TEST_CASE(decode_slug_accepts_plain_slug)
{
    std::string out;
    BOOST_TEST(AdminCommandEndpoints::decodeSlugSegment("abc", &out));
    BOOST_TEST(out == "abc");
    BOOST_TEST(AdminCommandEndpoints::decodeSlugSegment("a_b-9", &out));
    BOOST_TEST(out == "a_b-9");
    // Reserved slugs are not special-cased: only the grammar is applied.
    BOOST_TEST(AdminCommandEndpoints::decodeSlugSegment("admin", &out));
    BOOST_TEST(out == "admin");
}

BOOST_AUTO_TEST_CASE(decode_slug_rejects_hostile_segments)
{
    std::string out;
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment("", &out));
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment(".", &out));
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment("..", &out));
    BOOST_TEST(
        !AdminCommandEndpoints::decodeSlugSegment("%2e%2e", &out));  // ..
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment("a/b", &out));
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment("a%2fb", &out));  // /
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment("a%5cb", &out));  // \
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment("a%00b", &out));  // NUL
    BOOST_TEST(
        !AdminCommandEndpoints::decodeSlugSegment("a%01b", &out));  // ctrl
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment("a%25b", &out));  // %
    BOOST_TEST(
        !AdminCommandEndpoints::decodeSlugSegment("a b", &out));  // space
    BOOST_TEST(
        !AdminCommandEndpoints::decodeSlugSegment("ab", &out));  // 2 bytes
    BOOST_TEST(
        !AdminCommandEndpoints::decodeSlugSegment("%", &out));  // partial
    BOOST_TEST(
        !AdminCommandEndpoints::decodeSlugSegment("%2", &out));  // partial
    BOOST_TEST(
        !AdminCommandEndpoints::decodeSlugSegment("%zz", &out));  // non-hex
    BOOST_TEST(!AdminCommandEndpoints::decodeSlugSegment(std::string(65, 'a'),
                                                         &out));  // over-long
}

// --- dispatch: template matching, precedence, 405 ---------------------------

BOOST_AUTO_TEST_CASE(template_detail_route_captures_and_runs)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::get, "/admin/api/v1/things/abc");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body() == "{\"slug\":\"abc\"}");
}

BOOST_AUTO_TEST_CASE(exact_route_wins_over_template)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::get, "/admin/api/v1/things");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    // The exact `/things` route ran, not the `/things/{slug}` detail template.
    BOOST_TEST(res->body().find("\"exact\":true") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(trailing_slash_does_not_match)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::get, "/admin/api/v1/things/");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_TEST(!res.has_value());  // falls through to the router terminal 404
}

BOOST_AUTO_TEST_CASE(patch_on_list_path_is_not_misrouted_to_slug_handler)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::patch, "/admin/api/v1/things");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    // The exact `/things` route is GET-only; a wrong method on a known EXACT
    // path is now 405 + Allow (Task 04.0/02 ruling c), NOT the `{slug}` PATCH
    // handler (which it must never reach) and no longer a bare 404.
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 405);
    const auto allow = (*res)[bhttp::field::allow];
    const std::string allow_s(allow.data(), allow.size());
    BOOST_TEST(allow_s.find("GET") != std::string::npos);
    BOOST_TEST(allow_s.find("PATCH")
               == std::string::npos);  // not the slug route
}

BOOST_AUTO_TEST_CASE(wrong_method_on_known_shape_is_405_with_allow)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::delete_, "/admin/api/v1/things/abc");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 405);
    const auto allow = (*res)[bhttp::field::allow];
    const std::string allow_s(allow.data(), allow.size());
    BOOST_TEST(allow_s.find("GET") != std::string::npos);
    BOOST_TEST(allow_s.find("PATCH") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(hostile_slug_is_400_with_no_command)
{
    Fixture f;
    auto ep = f.build();
    // Encoded traversal: one segment that decodes to contain '/'.
    auto r = f.req(bhttp::verb::get, "/admin/api/v1/things/..%2Fetc");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
    BOOST_TEST(res->body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(query_cannot_override_path_slug)
{
    Fixture f;
    auto ep = f.build();
    // `slug` is not a declared filter on the detail route, so a query `slug`
    // is an unknown parameter -> 400 (the path value is authoritative).
    auto r = f.req(bhttp::verb::get, "/admin/api/v1/things/abc?slug=other");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
}

// --- registration-time validation -------------------------------------------

BOOST_AUTO_TEST_CASE(registration_rejects_two_param_segments)
{
    Fixture f;
    AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminObjectRoute bad;
    bad.method = bhttp::verb::get;
    bad.path = "/admin/api/v1/a/{slug}/{slug}";
    bad.command = "test.get";
    BOOST_CHECK_THROW(ep.registerObjectRoute(bad), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(registration_rejects_param_arg_filter_collision)
{
    Fixture f;
    AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminObjectRoute bad;
    bad.method = bhttp::verb::get;
    bad.path = "/admin/api/v1/a/{slug}";
    bad.command = "test.get";
    bad.path_param_arg = "slug";
    bad.filters = {{"slug", "slug"}};  // filter arg collides with path arg
    BOOST_CHECK_THROW(ep.registerObjectRoute(bad), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(builtin_url_pair_detail_and_update_are_registered)
{
    Fixture f;
    // The constructor registers GET + PATCH /admin/api/v1/url-pairs/{slug};
    // re-registering either must fail fast.
    AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    BOOST_CHECK_THROW(ep.registerObjectRoute(admin::urlPairDetailRoute()),
                      std::invalid_argument);
    BOOST_CHECK_THROW(ep.registerMutationRoute(admin::urlPairUpdateRoute()),
                      std::invalid_argument);
}
