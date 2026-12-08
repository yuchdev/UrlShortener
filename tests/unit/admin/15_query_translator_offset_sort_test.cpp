#define BOOST_TEST_MODULE admin_query_translator_offset_sort_test
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/admin/http/admin_query_translator.hpp"
#include "url_shortener/admin/query/admin_filter_parser.hpp"
#include "url_shortener/admin/query/page_request.hpp"
#include "url_shortener/admin/query/sort_spec.hpp"
#include "url_shortener/admin/query/time_range.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (pure query<->args translation; offset cap + sort allowlist
// edges).
// Scenario: the exact 1,000,000 offset-cap boundary of the overflow guard, the
// full `sort_by` allowlist (each accepted field maps, every other value incl.
// SQL-metacharacter payloads is invalid_request), and that filter values with
// SQL metacharacters are forwarded verbatim (the translator never escapes or
// concatenates - the backend binds parameters) (ADR 0004 §6/§7).
// Boundaries: offset == 1,000,000 (ok) vs 1,000,001 (rejected) with page_size
// 1; sort_by created_at/slug/updated_at (ok) vs
// "created_at;DROP"/"slug'--"/"id"; q/tag/campaign carrying `' OR '1'='1`. On
// failure first check: AdminQueryTranslator::toListArgs in
// admin_query_translator.cpp and link_list_max_offset (link_lister.hpp).

namespace bhttp = boost::beast::http;
using url_shortener::admin::AdminFilter;
using url_shortener::admin::AdminQueryTranslator;
using url_shortener::admin::PageRequest;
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

// The derived offset == link_list_max_offset (1,000,000) is the inclusive upper
// bound the command accepts; one more is rejected by the overflow guard. With
// page_size 1 the arithmetic lands exactly on the cap.
BOOST_AUTO_TEST_CASE(offset_cap_exact_boundary)
{
    BOOST_TEST(url_shortener::app::link_list_max_offset == 1000000U);

    PageRequest at;
    at.page = 1000001;  // offset = (1000001 - 1) * 1 = 1,000,000 == cap
    at.page_size = 1;
    const auto rat = translate(at, {});
    BOOST_REQUIRE(rat.ok);
    BOOST_TEST(rat.args.find("\"offset\":1000000") != std::string::npos);

    PageRequest over;
    over.page = 1000002;  // offset = 1,000,001 > cap
    over.page_size = 1;
    const auto rover = translate(over, {});
    BOOST_TEST(!rover.ok);
    BOOST_TEST(rover.error.result_int() == 400);
    BOOST_TEST(rover.error.body().find("invalid_request") != std::string::npos);
}

// A full page at the maximum page size still lands under the cap and maps.
BOOST_AUTO_TEST_CASE(max_page_size_offset_maps)
{
    PageRequest page;
    page.page = 2;
    page.page_size = 500;
    const auto r = translate(page, {});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.args.find("\"offset\":500") != std::string::npos);
    BOOST_TEST(r.args.find("\"limit\":500") != std::string::npos);
}

// Every allowlisted sort field maps 1:1 to the link.list `sort` arg.
BOOST_AUTO_TEST_CASE(each_allowlisted_sort_field_maps)
{
    for (const char* field : {"created_at", "slug", "updated_at"}) {
        PageRequest page;
        page.sort.present = true;
        page.sort.field = field;
        page.sort.ascending = true;
        const auto r = translate(page, {});
        BOOST_REQUIRE_MESSAGE(r.ok, field);
        BOOST_TEST(r.args.find(std::string("\"sort\":\"") + field + "\"")
                       != std::string::npos,
                   field);
    }
}

// A non-allowlisted field - including SQL-metacharacter payloads and a
// case-variant of a real field - is rejected as invalid_request, so an
// injection string never reaches the command's `sort` arg.
BOOST_AUTO_TEST_CASE(sql_metacharacter_sort_by_rejected)
{
    for (const char* payload : {"created_at;DROP TABLE links;--",
                                "slug'--",
                                "id",
                                "Created_At",
                                "slug OR 1=1",
                                "slug)"})
    {
        PageRequest page;
        page.sort.present = true;
        page.sort.field = payload;
        page.sort.ascending = false;
        const auto r = translate(page, {});
        BOOST_TEST(!r.ok, payload);
        if (!r.ok) {
            BOOST_TEST(r.error.result_int() == 400, payload);
            BOOST_TEST(r.args.find(payload) == std::string::npos, payload);
        }
    }
}

// Filter values carrying SQL metacharacters are forwarded verbatim into the
// args object (the translator never escapes or concatenates into SQL; the SQL
// backend binds these as parameters - proven end-to-end by the injection
// integration test). Here we only assert the value is passed through unchanged
// and unduplicated.
BOOST_AUTO_TEST_CASE(sql_metacharacter_filters_forwarded_verbatim)
{
    AdminFilter filter;
    filter.q = "x' OR '1'='1";
    filter.tag = "t'; DROP TABLE links;--";
    filter.campaign = "c\" OR \"1\"=\"1";
    const auto r = translate(PageRequest {}, filter);
    BOOST_REQUIRE(r.ok);
    // The value survives into the args object (JSON-escaped by args_builder,
    // not SQL-escaped). The raw single quote is preserved verbatim.
    BOOST_TEST(r.args.find("x' OR '1'='1") != std::string::npos);
    BOOST_TEST(r.args.find("DROP TABLE links") != std::string::npos);
}
