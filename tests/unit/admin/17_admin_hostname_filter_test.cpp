#define BOOST_TEST_MODULE admin_hostname_filter_test
#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

#include <boost/beast/http.hpp>

#include "url_shortener/admin/query/admin_filter_parser.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/query_params.hpp"

// Test type: unit (hostname-token validation for the domain filters).
// Scenario: target_domain and referrer_domain are validated as DNS hostnames,
// not arbitrary free text (review follow-up item 2): case-insensitive
// [A-Za-z0-9]([A-Za-z0-9.-]{0,251}[A-Za-z0-9])?, no consecutive dots, each label
// <= 63, no leading/trailing hyphen per label; a valid value is normalised to
// lower case before forwarding.
// Boundaries: at/just-beyond each rule - empty, leading/trailing dot, `..`,
// leading/trailing hyphen label, 63- vs 64-char label, total 253 vs 254 bytes,
// underscore/space/control bytes; and the lowercasing of a mixed-case host.
// On failure first check: isHostnameValue and AdminFilter::parse (host_fields) in
// admin_filter_parser.cpp.

namespace bhttp = boost::beast::http;
using url_shortener::admin::AdminFilter;
using url_shortener::admin::isHostnameValue;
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
    AdminFilter filter;
    bhttp::response<bhttp::string_body> error;
};

Parsed run(const std::vector<query_param>& params)
{
    ::ServerConfig config;
    const auto req = makeReq();
    Parsed out;
    out.ok = AdminFilter::parse(params, req, config, false, &out.filter,
                                &out.error);
    return out;
}

std::string label(std::size_t n)
{
    return std::string(n, 'a');
}

}  // namespace

BOOST_AUTO_TEST_CASE(accepts_valid_hostnames)
{
    BOOST_TEST(isHostnameValue("example.com"));
    BOOST_TEST(isHostnameValue("a"));
    BOOST_TEST(isHostnameValue("sub.example.co.uk"));
    BOOST_TEST(isHostnameValue("a-b.example.com"));  // hyphen inside a label
    BOOST_TEST(isHostnameValue("123.example.com"));  // digit-leading label
    BOOST_TEST(isHostnameValue(label(63) + ".com"));  // 63-char label is ok
}

BOOST_AUTO_TEST_CASE(rejects_malformed_hostnames)
{
    BOOST_TEST(!isHostnameValue(""));             // empty
    BOOST_TEST(!isHostnameValue(".example.com")); // leading dot
    BOOST_TEST(!isHostnameValue("example.com.")); // trailing dot
    BOOST_TEST(!isHostnameValue("a..b"));         // consecutive dots
    BOOST_TEST(!isHostnameValue("-example.com")); // leading hyphen label
    BOOST_TEST(!isHostnameValue("example-.com")); // trailing hyphen label
    BOOST_TEST(!isHostnameValue("exa_mple.com")); // underscore
    BOOST_TEST(!isHostnameValue("exa mple.com")); // space
    BOOST_TEST(!isHostnameValue("exam%70le.com"));  // percent
    BOOST_TEST(!isHostnameValue(label(64) + ".com"));  // 64-char label
    std::string ctrl = "a";
    ctrl.push_back('\n');
    ctrl += ".com";
    BOOST_TEST(!isHostnameValue(ctrl));  // control byte
}

BOOST_AUTO_TEST_CASE(total_length_boundary)
{
    // 253 bytes total: four 63-char labels would be 255 with dots, so build
    // exactly 253 - "a"*63 "." *3 then "a"*61 => 63+1+63+1+63+1+59 = 251... use
    // a precise construction of 253 valid bytes.
    std::string host = label(63) + "." + label(63) + "." + label(63) + "."
        + label(57);  // 63+1+63+1+63+1+57 = 249
    host += "." + label(3);  // + 1 + 3 = 253
    BOOST_TEST(host.size() == 253U);
    BOOST_TEST(isHostnameValue(host));

    std::string too_long = host + "x";  // 254 bytes
    BOOST_TEST(too_long.size() == 254U);
    BOOST_TEST(!isHostnameValue(too_long));
}

BOOST_AUTO_TEST_CASE(parse_validates_and_lowercases_domain_filters)
{
    const auto ok = run({{"target_domain", "Example.COM"},
                         {"referrer_domain", "Ref.Example.ORG"}});
    BOOST_REQUIRE(ok.ok);
    BOOST_TEST(ok.filter.target_domain.value() == "example.com");
    BOOST_TEST(ok.filter.referrer_domain.value() == "ref.example.org");

    const auto bad_target = run({{"target_domain", "bad_host"}});
    BOOST_TEST(!bad_target.ok);
    BOOST_TEST(bad_target.error.result_int() == 400);

    const auto bad_ref = run({{"referrer_domain", "-bad.example"}});
    BOOST_TEST(!bad_ref.ok);
    BOOST_TEST(bad_ref.error.result_int() == 400);
}
