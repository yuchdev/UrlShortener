#define BOOST_TEST_MODULE admin_query_translator_test
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/admin/http/admin_query_translator.hpp"
#include "url_shortener/admin/query/admin_filter_parser.hpp"
#include "url_shortener/admin/query/page_request.hpp"
#include "url_shortener/admin/query/page_response.hpp"
#include "url_shortener/admin/query/sort_spec.hpp"
#include "url_shortener/admin/query/time_range.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (pure query<->args translation).
// Scenario: the one translation (ADR 0004 §6/§7) - pagination/sort/filter ->
// link.list args, and the list result -> PageResponse. Sort allowlist, offset =
// (page-1)*page_size, q folding of short_code/target_domain, mutual
// exclusivity, overflow guard, items/total projection. Boundaries: bad sort_by,
// conflicting q sources, huge page (offset overflow), malformed result. On
// failure first check: AdminQueryTranslator in admin_query_translator.cpp and
// the link.list arg names (link_list_command.cpp).

namespace bhttp = boost::beast::http;
using url_shortener::admin::AdminFilter;
using url_shortener::admin::AdminQueryTranslator;
using url_shortener::admin::PageRequest;
using url_shortener::admin::PageResponse;
using url_shortener::admin::TimeRange;
using url_shortener::admin::urlPairsListRoute;
using url_shortener::commands::args_builder;

namespace
{

bhttp::request<bhttp::string_body> makeReq()
{
    bhttp::request<bhttp::string_body> r {
        bhttp::verb::get, "/admin/api/v1/url-pairs", 11};
    r.set(bhttp::field::host, "127.0.0.1:9000");
    return r;
}

struct Translated
{
    bool ok = false;
    std::string args;
    bhttp::response<bhttp::string_body> error;
};

Translated translate(const PageRequest& page, const AdminFilter& filter)
{
    ::ServerConfig config;
    const auto req = makeReq();
    AdminQueryTranslator t;
    args_builder out;
    Translated result;
    result.ok = t.toListArgs(urlPairsListRoute(),
                             page,
                             filter,
                             TimeRange {},
                             req,
                             config,
                             false,
                             &out,
                             &result.error);
    result.args = out.str();
    return result;
}

}  // namespace

BOOST_AUTO_TEST_CASE(pagination_maps_to_offset_and_limit)
{
    PageRequest page;
    page.page = 3;
    page.page_size = 25;
    const auto r = translate(page, {});
    BOOST_REQUIRE(r.ok);
    // offset = (3-1)*25 = 50, limit = 25.
    BOOST_TEST(r.args.find("\"offset\":50") != std::string::npos);
    BOOST_TEST(r.args.find("\"limit\":25") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(sort_maps_and_allowlist_enforced)
{
    PageRequest page;
    page.sort.present = true;
    page.sort.field = "slug";
    page.sort.ascending = true;
    const auto r = translate(page, {});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.args.find("\"sort\":\"slug\"") != std::string::npos);
    BOOST_TEST(r.args.find("\"order\":\"asc\"") != std::string::npos);

    PageRequest bad;
    bad.sort.present = true;
    bad.sort.field = "not_a_field";
    bad.sort.ascending = false;
    const auto br = translate(bad, {});
    BOOST_TEST(!br.ok);
    BOOST_TEST(br.error.result_int() == 400);
}

BOOST_AUTO_TEST_CASE(filters_forwarded)
{
    AdminFilter filter;
    filter.status = "all";
    filter.tag = "promo";
    filter.campaign = "spring";
    const auto r = translate(PageRequest {}, filter);
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.args.find("\"status\":\"all\"") != std::string::npos);
    BOOST_TEST(r.args.find("\"tag\":\"promo\"") != std::string::npos);
    BOOST_TEST(r.args.find("\"campaign\":\"spring\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(short_code_and_target_domain_fold_into_q)
{
    AdminFilter sc;
    sc.short_code = "abc";
    const auto r1 = translate(PageRequest {}, sc);
    BOOST_REQUIRE(r1.ok);
    BOOST_TEST(r1.args.find("\"q\":\"abc\"") != std::string::npos);

    AdminFilter td;
    td.target_domain = "example.com";
    const auto r2 = translate(PageRequest {}, td);
    BOOST_REQUIRE(r2.ok);
    BOOST_TEST(r2.args.find("\"q\":\"example.com\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(conflicting_q_sources_rejected)
{
    AdminFilter filter;
    filter.q = "one";
    filter.short_code = "two";
    const auto r = translate(PageRequest {}, filter);
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}

BOOST_AUTO_TEST_CASE(identity_filters_not_forwarded_to_link_list)
{
    AdminFilter filter;
    filter.visitor_profile_id = "vp-1";
    filter.risk_level = "high";
    const auto r = translate(PageRequest {}, filter);
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.args.find("visitor_profile_id") == std::string::npos);
    BOOST_TEST(r.args.find("risk_level") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(huge_page_offset_overflow_rejected)
{
    PageRequest page;
    page.page = 1000000000000LL;  // (page-1)*page_size overflows the offset cap
    page.page_size = 500;
    const auto r = translate(page, {});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}

BOOST_AUTO_TEST_CASE(from_list_result_projects_items_and_total)
{
    AdminQueryTranslator t;
    const std::string result =
        "{\"items\":[{\"slug\":\"a\"},{\"slug\":\"b\"}],"
        "\"offset\":0,\"limit\":50,\"total\":2}";
    bool ok = false;
    PageResponse page = t.fromListResult(result, &ok);
    BOOST_REQUIRE(ok);
    BOOST_TEST(page.items_json == "[{\"slug\":\"a\"},{\"slug\":\"b\"}]");
    BOOST_TEST(page.total == 2);
}

BOOST_AUTO_TEST_CASE(from_list_result_malformed_sets_not_ok)
{
    AdminQueryTranslator t;
    bool ok = true;
    t.fromListResult("not json", &ok);
    BOOST_TEST(!ok);
    t.fromListResult("{\"total\":2}", &ok);  // no items array
    BOOST_TEST(!ok);
}

// A `total` that is not a plain non-negative integer token (negative, fraction,
// exponent, over-long), a missing `total`, or an `items` that is not an array,
// is a handler programming error: ok=false (the endpoint answers 500, never a
// 200 with a bad body and never an exception) (review follow-up item 4).
BOOST_AUTO_TEST_CASE(from_list_result_rejects_bad_total_and_items)
{
    AdminQueryTranslator t;
    const std::string items = "\"items\":[]";
    for (const char* bad_total : {"-1", "2.0", "1e5", "12345678901234567890"}) {
        bool ok = true;
        const std::string body = "{" + items + ",\"total\":" + bad_total + "}";
        t.fromListResult(body, &ok);
        BOOST_TEST(!ok, bad_total);
    }
    // Missing total.
    bool ok_missing = true;
    t.fromListResult("{\"items\":[]}", &ok_missing);
    BOOST_TEST(!ok_missing);
    // items is an object, not an array.
    bool ok_obj = true;
    t.fromListResult("{\"items\":{},\"total\":0}", &ok_obj);
    BOOST_TEST(!ok_obj);
    // A legitimate zero total with an empty array is still accepted.
    bool ok_zero = false;
    t.fromListResult("{\"items\":[],\"total\":0}", &ok_zero);
    BOOST_TEST(ok_zero);
}

BOOST_AUTO_TEST_CASE(page_response_serializes_wire_shape)
{
    PageResponse page;
    page.items_json = "[{\"slug\":\"a\"}]";
    page.total = 7;
    page.page = 2;
    page.page_size = 10;
    BOOST_TEST(page.serialize()
               == "{\"items\":[{\"slug\":\"a\"}],\"total\":7,\"page\":2,"
                  "\"page_size\":10}");
}

// A default-constructed envelope serializes a sane wire value: empty items,
// zero total, page 1 and the default page size (not 0) (review follow-up
// item 8).
BOOST_AUTO_TEST_CASE(page_response_default_serializes_sane_wire_shape)
{
    const PageResponse page;
    BOOST_TEST(page.page == 1);
    BOOST_TEST(page.page_size
               == url_shortener::admin::k_admin_default_page_size);
    BOOST_TEST(page.serialize()
               == "{\"items\":[],\"total\":0,\"page\":1,\"page_size\":50}");
}
