#define BOOST_TEST_MODULE admin_page_request_test
#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

#include <boost/beast/http.hpp>

#include "url_shortener/admin/query/page_request.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/query_params.hpp"

// Test type: unit (pure query-primitive parsing).
// Scenario: the shared pagination/sort request (ADR 0004 §6, plan C3 wire
// format) - defaults, page_size capping (not rejection) above 500, below-range
// and non-integer rejection, sort both-or-neither, direction allowlist.
// Boundaries: page=0, page_size=0, page_size=10000 (capped), lone sort_by,
// bad sort_direction.
// On failure first check: PageRequest::parse in page_request.cpp and the
// makeApiErrorResponse envelope.

namespace bhttp = boost::beast::http;
using url_shortener::admin::k_admin_max_page_size;
using url_shortener::admin::PageRequest;
using url_shortener::http::query_param;

namespace
{

bhttp::request<bhttp::string_body> makeReq()
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::get,
                                          "/admin/api/v1/url-pairs", 11};
    r.set(bhttp::field::host, "127.0.0.1:9000");
    return r;
}

struct Parsed
{
    bool ok = false;
    PageRequest page;
    bhttp::response<bhttp::string_body> error;
};

Parsed run(const std::vector<query_param>& params)
{
    ::ServerConfig config;
    const auto req = makeReq();
    Parsed out;
    out.ok = PageRequest::parse(params, req, config, false, &out.page,
                                  &out.error);
    return out;
}

}  // namespace

BOOST_AUTO_TEST_CASE(defaults_when_absent)
{
    const auto r = run({});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.page.page == 1);
    BOOST_TEST(r.page.page_size == 50);
    BOOST_TEST(!r.page.sort.present);
}

BOOST_AUTO_TEST_CASE(valid_page_and_size)
{
    const auto r = run({{"page", "3"}, {"page_size", "25"}});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.page.page == 3);
    BOOST_TEST(r.page.page_size == 25);
}

BOOST_AUTO_TEST_CASE(page_size_above_cap_is_capped_not_rejected)
{
    const auto r = run({{"page_size", "10000"}});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.page.page_size == k_admin_max_page_size);
}

BOOST_AUTO_TEST_CASE(page_zero_rejected)
{
    const auto r = run({{"page", "0"}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
    BOOST_TEST(r.error.body().find("invalid_request") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(page_size_zero_rejected)
{
    const auto r = run({{"page_size", "0"}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}

BOOST_AUTO_TEST_CASE(non_integer_rejected)
{
    BOOST_TEST(!run({{"page", "x"}}).ok);
    BOOST_TEST(!run({{"page", "-1"}}).ok);
    BOOST_TEST(!run({{"page_size", "1.5"}}).ok);
}

BOOST_AUTO_TEST_CASE(sort_both_present)
{
    const auto r = run({{"sort_by", "created_at"}, {"sort_direction", "asc"}});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.page.sort.present);
    BOOST_TEST(r.page.sort.field == "created_at");
    BOOST_TEST(r.page.sort.ascending);
}

BOOST_AUTO_TEST_CASE(sort_only_one_present_rejected)
{
    BOOST_TEST(!run({{"sort_by", "created_at"}}).ok);
    BOOST_TEST(!run({{"sort_direction", "desc"}}).ok);
}

BOOST_AUTO_TEST_CASE(sort_direction_must_be_asc_or_desc)
{
    const auto r = run({{"sort_by", "slug"}, {"sort_direction", "sideways"}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}
