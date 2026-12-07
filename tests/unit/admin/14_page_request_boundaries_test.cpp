#define BOOST_TEST_MODULE admin_page_request_boundaries_test
#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

#include <boost/beast/http.hpp>

#include "url_shortener/admin/query/page_request.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/query_params.hpp"

// Test type: unit (pure query-primitive parsing; lexical boundaries).
// Scenario: the exhaustive lexical boundary table for `page`/`page_size` and the
// case-sensitivity of `sort_direction` (ADR 0004 §6, plan C3 wire format) that
// 10_page_request_test only samples. `parse_nonneg_int` accepts exactly
// `^[0-9]{1,18}$`: every sign, non-digit, whitespace, leading `+` and 19-digit
// value must be rejected; leading zeros are decimal, not octal; a value above
// 500 is capped (not rejected); below 1 is rejected.
// Boundaries: page_size 1/500/501; page 1; 18-digit vs 19-digit; "+5"; " 5";
// "5 "; "007"; "0x10"; "1e3"; sort_direction "ASC"/"Desc".
// On failure first check: parse_nonneg_int / PageRequest::parse in
// page_request.cpp.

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

// Asserts a rejected parse renders a 400 invalid_request envelope.
void expect_rejected(const std::vector<query_param>& params, const char* label)
{
    const auto r = run(params);
    BOOST_TEST(!r.ok, label << " should be rejected");
    if (!r.ok) {
        BOOST_TEST(r.error.result_int() == 400, label);
        BOOST_TEST(r.error.body().find("invalid_request") != std::string::npos,
                   label);
    }
}

}  // namespace

// The smallest valid page/page_size (1) is accepted verbatim.
BOOST_AUTO_TEST_CASE(page_and_size_one_accepted)
{
    const auto r = run({{"page", "1"}, {"page_size", "1"}});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.page.page == 1);
    BOOST_TEST(r.page.page_size == 1);
}

// page_size exactly at the 500 cap is accepted unchanged; 501 is capped to 500.
BOOST_AUTO_TEST_CASE(page_size_cap_boundary)
{
    const auto at = run({{"page_size", "500"}});
    BOOST_REQUIRE(at.ok);
    BOOST_TEST(at.page.page_size == 500);
    BOOST_TEST(k_admin_max_page_size == 500);

    const auto over = run({{"page_size", "501"}});
    BOOST_REQUIRE(over.ok);
    BOOST_TEST(over.page.page_size == k_admin_max_page_size);
}

// An 18-digit value fits long long and parses; a 19-digit value is rejected
// before any std::stoll overflow can occur.
BOOST_AUTO_TEST_CASE(very_large_numbers)
{
    const std::string eighteen(18, '9');  // 999999999999999999
    const auto ok = run({{"page", eighteen}});
    BOOST_REQUIRE(ok.ok);
    BOOST_TEST(ok.page.page == 999999999999999999LL);

    const std::string nineteen(19, '9');
    expect_rejected({{"page", nineteen}}, "19-digit page");
    expect_rejected({{"page_size", nineteen}}, "19-digit page_size");
}

// Leading `+`, surrounding whitespace, and any non-digit shape are rejected
// (the grammar is strictly `^[0-9]{1,18}$`, no sign and no trimming).
BOOST_AUTO_TEST_CASE(sign_and_whitespace_rejected)
{
    expect_rejected({{"page", "+5"}}, "leading plus");
    expect_rejected({{"page", " 5"}}, "leading space");
    expect_rejected({{"page", "5 "}}, "trailing space");
    expect_rejected({{"page", "-1"}}, "negative");
    expect_rejected({{"page_size", "+5"}}, "page_size leading plus");
    expect_rejected({{"page_size", "5\t"}}, "page_size tab");
}

// Leading zeros are tolerated and interpreted as decimal, never octal
// (`007` -> 7, `010` -> 10 not 8).
BOOST_AUTO_TEST_CASE(leading_zeros_are_decimal)
{
    const auto a = run({{"page", "007"}});
    BOOST_REQUIRE(a.ok);
    BOOST_TEST(a.page.page == 7);

    const auto b = run({{"page_size", "010"}});
    BOOST_REQUIRE(b.ok);
    BOOST_TEST(b.page.page_size == 10);
}

// Numeric-looking-but-not-decimal tokens are rejected.
BOOST_AUTO_TEST_CASE(non_decimal_tokens_rejected)
{
    expect_rejected({{"page", "0x10"}}, "hex");
    expect_rejected({{"page", "1e3"}}, "scientific");
    expect_rejected({{"page", "1.0"}}, "decimal point");
    expect_rejected({{"page", ""}}, "empty value");
}

// `sort_direction` is matched case-sensitively against exactly `asc`/`desc`.
BOOST_AUTO_TEST_CASE(sort_direction_case_sensitive)
{
    expect_rejected({{"sort_by", "slug"}, {"sort_direction", "ASC"}}, "ASC");
    expect_rejected({{"sort_by", "slug"}, {"sort_direction", "Desc"}}, "Desc");
    expect_rejected({{"sort_by", "slug"}, {"sort_direction", "DESC"}}, "DESC");

    const auto ok = run({{"sort_by", "slug"}, {"sort_direction", "desc"}});
    BOOST_REQUIRE(ok.ok);
    BOOST_TEST(ok.page.sort.present);
    BOOST_TEST(!ok.page.sort.ascending);
}
