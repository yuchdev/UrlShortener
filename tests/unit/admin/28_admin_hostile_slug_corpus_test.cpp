#define BOOST_TEST_MODULE admin_hostile_slug_corpus_test
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (T-157 path-template hardening, the hostile {slug} corpus
// driven through the full dispatch pipeline with a command spy).
// Scenario: every hostile {slug} value in the corpus is rejected with 400
// invalid_request BEFORE any command runs — proven by a spy command descriptor
// whose handler increments a shared counter that must stay 0 for each hostile
// input and increments only for a grammar-valid slug. The detail template, a
// sub-resource template, and the exact list route coexist; a slug that is
// literally a sibling route literal ("links", "overview", "timeseries") is NOT
// shadowed — it reaches the {slug} handler (the literal only ever matches its
// own fixed segment position), which is reported as "not shadowable" rather
// than a finding. A double-encoded %252F decodes exactly once to a surviving
// '%' and is refused.
// Boundaries: 64-byte accept vs 65-byte reject; 2-byte reject; reserved-word
// slug accepted by grammar; upper/lower case; trailing slash (nullopt);
// query/fragment after the slug; exact-vs-template precedence.
// On failure first check: AdminCommandEndpoints::decodeSlugSegment / dispatch
// in admin_command_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using admin::AdminCommandEndpoints;

namespace
{

using commands::ArgSpec;
using commands::ArgType;

// A spy counter shared with the command handlers so a test can prove whether a
// command ran at all for a given request.
struct SpyCounters
{
    int detail = 0;
    int events = 0;
    int list = 0;
};

SpyCounters* g_spy = nullptr;

commands::CommandDescriptor detailCmd()
{
    commands::CommandDescriptor d;
    d.name = "spy.detail";
    d.summary = "detail spy";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.required = true;
    d.args = {slug};
    d.handler = [](commands::CommandContext&, const commands::ArgsView& a)
    {
        if (g_spy != nullptr) {
            ++g_spy->detail;
        }
        commands::CommandResult r;
        r.result_json =
            "{\"slug\":\"" + a.get_string("slug").value_or("") + "\"}";
        return r;
    };
    return d;
}

commands::CommandDescriptor eventsCmd()
{
    commands::CommandDescriptor d = detailCmd();
    d.name = "spy.events";
    d.handler = [](commands::CommandContext&, const commands::ArgsView& a)
    {
        if (g_spy != nullptr) {
            ++g_spy->events;
        }
        commands::CommandResult r;
        r.result_json =
            "{\"slug\":\"" + a.get_string("slug").value_or("") + "\"}";
        return r;
    };
    return d;
}

commands::CommandDescriptor listCmd()
{
    commands::CommandDescriptor d;
    d.name = "spy.list";
    d.summary = "list spy";
    d.permission = commands::Permission::read;
    d.kind = commands::ExecutionKind::sync;
    d.handler = [](commands::CommandContext&, const commands::ArgsView&)
    {
        if (g_spy != nullptr) {
            ++g_spy->list;
        }
        commands::CommandResult r;
        r.result_json = "{\"items\":[]}";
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
    SpyCounters spy;

    Fixture()
    {
        registry->add(detailCmd());
        registry->add(eventsCmd());
        registry->add(listCmd());
        g_spy = &spy;
    }

    ~Fixture() { g_spy = nullptr; }

    AdminCommandEndpoints build()
    {
        AdminCommandEndpoints ep(registry, config.admin, clock);
        // Exact list route, detail template, and a sub-resource template that
        // mirror the real /admin/api/v1/things shape.
        admin::AdminObjectRoute list;
        list.method = bhttp::verb::get;
        list.path = "/admin/api/v1/things";
        list.command = "spy.list";
        ep.registerObjectRoute(list);

        admin::AdminObjectRoute detail;
        detail.method = bhttp::verb::get;
        detail.path = "/admin/api/v1/things/{slug}";
        detail.command = "spy.detail";
        ep.registerObjectRoute(detail);

        admin::AdminObjectRoute events;
        events.method = bhttp::verb::get;
        events.path = "/admin/api/v1/things/{slug}/events";
        events.command = "spy.events";
        ep.registerObjectRoute(events);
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

    bhttp::request<bhttp::string_body> get(const std::string& target) const
    {
        bhttp::request<bhttp::string_body> r {bhttp::verb::get, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }
};

}  // namespace

// Each hostile slug on the detail route is a 400 invalid_request and runs NO
// command (the spy detail counter never advances).
BOOST_AUTO_TEST_CASE(hostile_detail_slug_is_400_and_runs_no_command)
{
    Fixture f;
    auto ep = f.build();
    const std::string base = "/admin/api/v1/things/";
    const std::vector<std::string> hostile = {
        "..",  // dot-dot segment
        ".",  // dot segment
        "%2e%2e",  // encoded ..
        "a%2Fb",  // encoded /
        "a%5Cb",  // encoded backslash
        "a%00b",  // NUL
        "a%01b",  // control byte
        "%",  // partial percent
        "%zz",  // non-hex percent
        "%252F",  // double-encoded slash -> surviving '%'
        std::string(65, 'a'),  // over the 64-byte bound
        "ab",  // under the 3-byte minimum
        "a b",  // space
        "-abc",  // leading '-' violates grammar
    };
    for (const std::string& slug : hostile) {
        auto r = f.get(base + slug);
        const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
        BOOST_REQUIRE_MESSAGE(res.has_value(), "slug=" << slug);
        BOOST_TEST_INFO("slug=" << slug);
        BOOST_TEST(res->result_int() == 400);
        BOOST_TEST(res->body().find("\"code\":\"invalid_request\"")
                   != std::string::npos);
    }
    // Not one hostile input reached a command.
    BOOST_TEST(f.spy.detail == 0);
    BOOST_TEST(f.spy.events == 0);
    BOOST_TEST(f.spy.list == 0);
}

// A grammar-valid slug (incl. exactly 64 bytes, mixed case) reaches the detail
// command; the sub-resource template reaches its own command.
BOOST_AUTO_TEST_CASE(valid_slug_reaches_detail_and_events_commands)
{
    Fixture f;
    auto ep = f.build();
    const std::string base = "/admin/api/v1/things/";

    for (const std::string& slug :
         {std::string("AbC9_-"), std::string(64, 'a')})
    {
        auto r = f.get(base + slug);
        const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
        BOOST_REQUIRE(res.has_value());
        BOOST_TEST(res->result_int() == 200);
    }
    BOOST_TEST(f.spy.detail == 2);

    auto ev = f.get(base + "abc/events");
    const auto res = ep.dispatch(ev, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_TEST(res->result_int() == 200);
    BOOST_TEST(f.spy.events == 1);
}

// Precedence: /analytics/links (exact) runs the list command; it is not
// shadowed by the {slug} detail template, and vice versa.
BOOST_AUTO_TEST_CASE(exact_list_route_wins_over_detail_template)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.get("/admin/api/v1/things");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_TEST(res->result_int() == 200);
    BOOST_TEST(res->body().find("\"items\"") != std::string::npos);
    BOOST_TEST(f.spy.list == 1);
    BOOST_TEST(f.spy.detail == 0);  // the template did not fire
}

// A slug that is literally a sibling route literal word ("links", "overview",
// "timeseries") is NOT shadowed: it occupies the {slug} position and reaches
// the detail command unchanged. There is no path at which a real slug can be
// captured by a fixed literal segment, so this is reported as "not shadowable",
// not a finding.
BOOST_AUTO_TEST_CASE(literal_word_slug_is_not_shadowed_reaches_detail)
{
    Fixture f;
    auto ep = f.build();
    const std::string base = "/admin/api/v1/things/";
    int expected = 0;
    for (const std::string& word : {"links", "overview", "timeseries"}) {
        auto r = f.get(base + word);
        const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
        BOOST_REQUIRE(res.has_value());
        BOOST_TEST_INFO("word=" << word);
        BOOST_TEST(res->result_int() == 200);
        BOOST_TEST(res->body().find("\"slug\":\"" + word + "\"")
                   != std::string::npos);
        ++expected;
    }
    BOOST_TEST(f.spy.detail == expected);
    BOOST_TEST(f.spy.list == 0);
}

// A trailing slash does not match the template (falls through to the router
// terminal 404) and runs no command.
BOOST_AUTO_TEST_CASE(trailing_slash_runs_no_command)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.get("/admin/api/v1/things/");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_TEST(!res.has_value());
    BOOST_TEST(f.spy.detail == 0);
    BOOST_TEST(f.spy.list == 0);
}

// A fragment character in the slug position is part of the path segment and
// violates the grammar -> 400, no command.
BOOST_AUTO_TEST_CASE(fragment_in_slug_is_400_no_command)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.get("/admin/api/v1/things/abc#frag");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_TEST(res->result_int() == 400);
    BOOST_TEST(f.spy.detail == 0);
}

// A query string after a valid slug is parsed off; an undeclared query
// parameter on the detail route is 400 (unknown parameter), still no command
// body executed against an unknown filter.
BOOST_AUTO_TEST_CASE(undeclared_query_param_after_slug_is_400)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.get("/admin/api/v1/things/abc?bogus=1");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_TEST(res->result_int() == 400);
}
