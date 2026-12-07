#define BOOST_TEST_MODULE admin_list_route_generic_test
#include <boost/test/unit_test.hpp>

#include <string>

#include <boost/beast/http.hpp>

#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/admin/http/admin_query_translator.hpp"
#include "url_shortener/admin/query/admin_filter_parser.hpp"
#include "url_shortener/admin/query/page_request.hpp"
#include "url_shortener/admin/query/time_range.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (the route-driven, per-command-free translator).
// Scenario: the translator forwards exactly the filters a route declares, under
// the arg names the route maps them to, and (when the route enables a time
// range) forwards from/to/bucket/timezone under the mapped arg names - proving
// the adapter carries no per-command logic (review follow-up items 1/3). A
// filter that is parsed but NOT declared by the route is never forwarded; two
// filters folded into one arg are mutually exclusive.
// Boundaries: a second, non-url-pairs route whose filter set and arg mapping
// differ from the built-in url-pairs route; time range enabled with custom arg
// names; an undeclared filter present on the struct; a fold conflict.
// On failure first check: AdminQueryTranslator::toListArgs and AdminListRoute in
// admin_query_translator.cpp / admin_list_route.hpp.

namespace bhttp = boost::beast::http;
using url_shortener::admin::AdminFilter;
using url_shortener::admin::AdminListRoute;
using url_shortener::admin::AdminQueryTranslator;
using url_shortener::admin::PageRequest;
using url_shortener::admin::TimeRange;
using url_shortener::commands::args_builder;

namespace
{

bhttp::request<bhttp::string_body> makeReq()
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::get,
                                          "/admin/api/v1/analytics", 11};
    r.set(bhttp::field::host, "127.0.0.1:9000");
    return r;
}

// A hypothetical analytics-style list route distinct from url-pairs: a different
// filter set, custom arg-name mappings, a fold group, and an enabled time range
// with custom arg names.
AdminListRoute analyticsRoute()
{
    AdminListRoute route;
    route.method = bhttp::verb::get;
    route.path = "/admin/api/v1/analytics";
    route.command = "analytics.timeseries";
    route.sort_allowlist = {"bucket"};
    route.filters = {
        {"visitor_profile_id", "visitor", false},
        {"referrer_domain", "ref", false},
        // short_code and q both fold into the "subject" arg.
        {"short_code", "subject", true},
        {"q", "subject", true},
    };
    route.accepts_time_range = true;
    route.from_arg = "start";
    route.to_arg = "end";
    route.bucket_arg = "granularity";
    route.timezone_arg = "tz";
    return route;
}

struct Translated
{
    bool ok = false;
    std::string args;
    bhttp::response<bhttp::string_body> error;
};

Translated translate(const AdminListRoute& route,
                     const PageRequest& page,
                     const AdminFilter& filter,
                     const TimeRange& range)
{
    ::ServerConfig config;
    const auto req = makeReq();
    AdminQueryTranslator t;
    args_builder out;
    Translated result;
    result.ok = t.toListArgs(route, page, filter, range, req, config, false,
                             &out, &result.error);
    result.args = out.str();
    return result;
}

}  // namespace

// Declared filters are forwarded under their mapped (non-default) arg names.
BOOST_AUTO_TEST_CASE(declared_filters_forwarded_under_mapped_arg_names)
{
    AdminFilter filter;
    filter.visitor_profile_id = "vp-1";
    filter.referrer_domain = "ref.example";
    const auto r = translate(analyticsRoute(), PageRequest {}, filter,
                             TimeRange {});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.args.find("\"visitor\":\"vp-1\"") != std::string::npos);
    BOOST_TEST(r.args.find("\"ref\":\"ref.example\"") != std::string::npos);
    // The source wire names never leak into the args object.
    BOOST_TEST(r.args.find("visitor_profile_id") == std::string::npos);
    BOOST_TEST(r.args.find("referrer_domain") == std::string::npos);
}

// A filter that is parsed but NOT declared by the route is never forwarded.
BOOST_AUTO_TEST_CASE(undeclared_filter_not_forwarded)
{
    AdminFilter filter;
    filter.status = "all";   // not declared on the analytics route
    filter.campaign = "spring";
    const auto r = translate(analyticsRoute(), PageRequest {}, filter,
                             TimeRange {});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.args.find("status") == std::string::npos);
    BOOST_TEST(r.args.find("campaign") == std::string::npos);
}

// The route's fold group is mutually exclusive and forwards the single value
// under the shared arg.
BOOST_AUTO_TEST_CASE(fold_group_is_route_configuration)
{
    AdminFilter one;
    one.q = "needle";
    const auto r1 = translate(analyticsRoute(), PageRequest {}, one,
                              TimeRange {});
    BOOST_REQUIRE(r1.ok);
    BOOST_TEST(r1.args.find("\"subject\":\"needle\"") != std::string::npos);

    AdminFilter both;
    both.q = "a";
    both.short_code = "b";
    const auto r2 = translate(analyticsRoute(), PageRequest {}, both,
                              TimeRange {});
    BOOST_TEST(!r2.ok);
    BOOST_TEST(r2.error.result_int() == 400);
}

// When the route enables a time range, from/to/bucket/timezone are forwarded
// under the route's mapped arg names.
BOOST_AUTO_TEST_CASE(time_range_forwarded_under_mapped_arg_names)
{
    TimeRange range;
    range.present = true;
    range.from = 1000;
    range.to = 2000;
    range.bucket = "day";
    range.timezone = "UTC";
    const auto r = translate(analyticsRoute(), PageRequest {}, AdminFilter {},
                             range);
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.args.find("\"start\":1000") != std::string::npos);
    BOOST_TEST(r.args.find("\"end\":2000") != std::string::npos);
    BOOST_TEST(r.args.find("\"granularity\":\"day\"") != std::string::npos);
    BOOST_TEST(r.args.find("\"tz\":\"UTC\"") != std::string::npos);
}
