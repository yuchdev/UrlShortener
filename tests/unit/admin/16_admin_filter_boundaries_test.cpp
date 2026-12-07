#define BOOST_TEST_MODULE admin_filter_boundaries_test
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include <boost/beast/http.hpp>

#include "url_shortener/admin/query/admin_filter_parser.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/query_params.hpp"

// Test type: unit (pure query-primitive parsing; byte-exact filter boundaries).
// Scenario: the free-text filter cap is a BYTE cap (128), so a multi-byte UTF-8
// value must be measured in bytes not code points, and control bytes (incl.
// CR/LF) are rejected regardless of position (ADR 0004 §7, plan C3). Also pins
// the reconciled vocabulary: no `ips:read_full` / `bot_status` field survives
// (ADR 0004 §5 ruling 3, spec 04 req 3).
// Boundaries: 64x 2-byte chars = 128 bytes (ok) vs 65x = 130 bytes (rejected);
// 127 ASCII + one 2-byte char = 129 bytes (rejected at the byte boundary);
// embedded CR, LF, and a mid-string control byte; id grammar 64 vs 65.
// On failure first check: isFreeTextValue / isIdValue / adminFilterNames in
// admin_filter_parser.cpp.

namespace bhttp = boost::beast::http;
using url_shortener::admin::adminFilterNames;
using url_shortener::admin::AdminFilter;
using url_shortener::admin::isFreeTextValue;
using url_shortener::admin::isIdValue;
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

bool parse_ok(const std::vector<query_param>& params)
{
    ::ServerConfig config;
    const auto req = makeReq();
    AdminFilter filter;
    bhttp::response<bhttp::string_body> error;
    return AdminFilter::parse(params, req, config, false, &filter, &error);
}

// Builds a string of `count` copies of the two-byte UTF-8 sequence for U+00E9
// ('é' = 0xC3 0xA9), i.e. 2*count bytes / count code points.
std::string two_byte_chars(std::size_t count)
{
    std::string out;
    out.reserve(count * 2);
    for (std::size_t i = 0; i < count; ++i) {
        out += "\xC3\xA9";
    }
    return out;
}

}  // namespace

// The free-text cap counts bytes: 128 bytes of multi-byte UTF-8 (64 code
// points) is accepted; 130 bytes (65 code points) is rejected.
BOOST_AUTO_TEST_CASE(free_text_byte_cap_on_multibyte_utf8)
{
    BOOST_TEST(isFreeTextValue(two_byte_chars(64)));   // 128 bytes
    BOOST_TEST(!isFreeTextValue(two_byte_chars(65)));  // 130 bytes
}

// The cap bites exactly at the byte boundary even when a multi-byte character
// straddles it: 127 ASCII + one 2-byte char = 129 bytes is rejected, while
// 126 ASCII + one 2-byte char = 128 bytes is accepted.
BOOST_AUTO_TEST_CASE(free_text_byte_boundary_with_trailing_multibyte)
{
    BOOST_TEST(isFreeTextValue(std::string(126, 'a') + "\xC3\xA9"));   // 128
    BOOST_TEST(!isFreeTextValue(std::string(127, 'a') + "\xC3\xA9"));  // 129
}

// Control bytes anywhere - including CR and LF (header/log injection shapes) -
// are rejected.
BOOST_AUTO_TEST_CASE(control_bytes_rejected)
{
    BOOST_TEST(!isFreeTextValue(std::string("a\rb")));  // CR
    BOOST_TEST(!isFreeTextValue(std::string("a\nb")));  // LF
    BOOST_TEST(!isFreeTextValue(std::string("a\r\nb")));
    std::string leading;
    leading.push_back('\x01');
    leading += "value";
    BOOST_TEST(!isFreeTextValue(leading));
    std::string del;  // 0x7F DEL is a control byte too
    del.push_back('\x7F');
    BOOST_TEST(!isFreeTextValue(del));
}

// A CR/LF reaching the `q` filter through parse() is a 400, not a silent accept.
BOOST_AUTO_TEST_CASE(control_byte_in_q_rejected_by_parse)
{
    BOOST_TEST(!parse_ok({{"q", std::string("a\r\nb")}}));
    BOOST_TEST(!parse_ok({{"tag", std::string("x\ny")}}));
}

// id-grammar fields bite exactly at 64/65 bytes and reject any non
// `[A-Za-z0-9_-]` byte (a multi-byte char is non-id by charset).
BOOST_AUTO_TEST_CASE(id_grammar_boundary)
{
    BOOST_TEST(isIdValue(std::string(64, 'a')));
    BOOST_TEST(!isIdValue(std::string(65, 'a')));
    BOOST_TEST(!isIdValue("\xC3\xA9"));  // multi-byte char is not id charset
    BOOST_TEST(!parse_ok({{"short_code", std::string(65, 'a')}}));
}

// The reconciled vocabulary carries no dropped/forbidden identity field: neither
// `ips:read_full` nor `bot_status` is a recognized filter name (ADR 0004 ruling
// 3; the AdminFilter struct also has no such member - a compile-time guarantee).
BOOST_AUTO_TEST_CASE(no_dropped_identity_fields_in_vocabulary)
{
    const std::vector<std::string>& names = adminFilterNames();
    for (const char* forbidden :
         {"ips:read_full", "ips_read_full", "bot_status", "read_full"}) {
        const bool present =
            std::find(names.begin(), names.end(), forbidden) != names.end();
        BOOST_TEST(!present, forbidden << " must not be a filter name");
    }
    // The vocabulary is exactly the reconciled set (no accidental additions).
    // Task 04.0/02 added `status_code` for the `analytics.link_events` route;
    // Task 05.0/02 (D1 fix) added `provider` for the `fingerprint.list` route.
    BOOST_TEST(names.size() == 13U);
}
