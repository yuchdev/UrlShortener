#define BOOST_TEST_MODULE admin_filter_parser_test
#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

#include <boost/beast/http.hpp>

#include "url_shortener/admin/query/admin_filter_parser.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/query_params.hpp"

// Test type: unit (pure query-primitive parsing).
// Scenario: the shared filter vocabulary (ADR 0004 §7) - one generic parser;
// id-grammar fields [A-Za-z0-9_-]{1,64}, free-text fields <=128 bytes with no
// control bytes; absent fields omitted; identity-side fields still parsed.
// Boundaries: 64- vs 65-char id, bad id char, 128- vs 129-char free text,
// control byte in free text.
// On failure first check: AdminFilter::parse / isIdValue / isFreeTextValue in
// admin_filter_parser.cpp.

namespace bhttp = boost::beast::http;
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

}  // namespace

BOOST_AUTO_TEST_CASE(id_value_grammar)
{
    BOOST_TEST(isIdValue("abc-123_XYZ"));
    BOOST_TEST(isIdValue(std::string(64, 'a')));
    BOOST_TEST(!isIdValue(""));
    BOOST_TEST(!isIdValue(std::string(65, 'a')));
    BOOST_TEST(!isIdValue("has space"));
    BOOST_TEST(!isIdValue("dot.value"));
}

BOOST_AUTO_TEST_CASE(free_text_value_rule)
{
    BOOST_TEST(isFreeTextValue("hello world"));
    BOOST_TEST(isFreeTextValue(std::string(128, 'x')));
    BOOST_TEST(!isFreeTextValue(std::string(129, 'x')));
    std::string with_control = "a";
    with_control.push_back('\x07');
    BOOST_TEST(!isFreeTextValue(with_control));
}

BOOST_AUTO_TEST_CASE(full_vocabulary_parsed)
{
    const auto r = run({{"short_code", "abc"},
                        {"target_domain", "example.com"},
                        {"status", "active"},
                        {"tag", "promo"},
                        {"campaign", "spring"},
                        {"q", "needle"},
                        {"visitor_profile_id", "vp-1"},
                        {"fingerprint_id", "fp-1"},
                        {"ip_id", "ip-1"},
                        {"referrer_domain", "ref.example"},
                        {"risk_level", "high"}});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.filter.short_code.value() == "abc");
    BOOST_TEST(r.filter.target_domain.value() == "example.com");
    BOOST_TEST(r.filter.q.value() == "needle");
    BOOST_TEST(r.filter.visitor_profile_id.value() == "vp-1");
    BOOST_TEST(r.filter.risk_level.value() == "high");
}

BOOST_AUTO_TEST_CASE(absent_fields_omitted)
{
    const auto r = run({{"q", "x"}});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.filter.q.has_value());
    BOOST_TEST(!r.filter.tag.has_value());
    BOOST_TEST(!r.filter.short_code.has_value());
}

BOOST_AUTO_TEST_CASE(malformed_id_rejected)
{
    const auto r = run({{"short_code", "bad id!"}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
    BOOST_TEST(r.error.body().find("invalid_request") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(over_long_free_text_rejected)
{
    const auto r = run({{"q", std::string(129, 'a')}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}

// D1: the provider filter is a conservative lower-case token [a-z0-9_]{1,64},
// and - unlike free text - an empty, over-long, or space-bearing value is 400.
BOOST_AUTO_TEST_CASE(provider_value_grammar)
{
    using url_shortener::admin::isProviderValue;
    BOOST_TEST(isProviderValue("thumbmark"));
    BOOST_TEST(isProviderValue("fingerprint_pro"));
    BOOST_TEST(isProviderValue("noop"));
    BOOST_TEST(isProviderValue(std::string(64, 'a')));
    BOOST_TEST(!isProviderValue(""));
    BOOST_TEST(!isProviderValue(std::string(65, 'a')));
    BOOST_TEST(!isProviderValue("a b"));
    BOOST_TEST(!isProviderValue("Thumbmark"));  // upper case rejected
}

BOOST_AUTO_TEST_CASE(provider_filter_parsed_and_reaches_struct)
{
    const auto r = run({{"provider", "thumbmark"}});
    BOOST_REQUIRE(r.ok);
    BOOST_REQUIRE(r.filter.provider.has_value());
    BOOST_TEST(r.filter.provider.value() == "thumbmark");
}

BOOST_AUTO_TEST_CASE(empty_provider_rejected)
{
    const auto r = run({{"provider", ""}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}

BOOST_AUTO_TEST_CASE(over_long_provider_rejected)
{
    const auto r = run({{"provider", std::string(65, 'a')}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}

BOOST_AUTO_TEST_CASE(provider_with_space_rejected)
{
    const auto r = run({{"provider", "a b"}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}
