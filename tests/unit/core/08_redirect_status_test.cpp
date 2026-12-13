/** @file 08_redirect_status_test.cpp @brief Unit tests: HTTP status conversions and redirect status selection. */
#define BOOST_TEST_MODULE RedirectStatusTest
#include <url_shortener/core/http_status.hpp>

#include <type_traits>

#include <boost/test/unit_test.hpp>
#include <url_shortener/url_shortener.hpp>

using namespace url_shortener;
namespace http = boost::beast::http;

/**
 * [Unit][Core] HTTP status conversions preserve numeric wire values.
 *
 * Scenario: Convert Beast enumerators to signed and unsigned status codes.
 * Boundaries: Unknown status and representatives of all five status classes;
 *   the conversion header is included first to check self-containment.
 * On failure: Check the conversion helpers and their standard-library includes.
 */
BOOST_AUTO_TEST_CASE(http_status_numeric_conversions)
{
    static_assert(std::is_same_v<decltype(toUnsigned(http::status::ok)), unsigned>);
    static_assert(std::is_same_v<decltype(toInt(http::status::ok)), int>);
    static_assert(toUnsigned(http::status::ok) == 200u);
    static_assert(toInt(http::status::ok) == 200);
    static_assert(noexcept(toUnsigned(http::status::ok)));
    static_assert(noexcept(toInt(http::status::ok)));

    BOOST_TEST(toUnsigned(http::status::unknown) == 0u);
    BOOST_TEST(toUnsigned(http::status::continue_) == 100u);
    BOOST_TEST(toUnsigned(http::status::no_content) == 204u);
    BOOST_TEST(toUnsigned(http::status::found) == 302u);
    BOOST_TEST(toUnsigned(http::status::not_found) == 404u);
    BOOST_TEST(toUnsigned(http::status::service_unavailable) == 503u);

    BOOST_TEST(toInt(http::status::unknown) == 0);
    BOOST_TEST(toInt(http::status::continue_) == 100);
    BOOST_TEST(toInt(http::status::no_content) == 204);
    BOOST_TEST(toInt(http::status::found) == 302);
    BOOST_TEST(toInt(http::status::not_found) == 404);
    BOOST_TEST(toInt(http::status::service_unavailable) == 503);
}

/**
 * [Unit][Core] Redirect status maps correctly from redirect type.
 *
 * Scenario:
 *   Given one temporary link and one permanent link.
 *   When redirectStatusFor() is called.
 *   Then temporary maps to 302 and permanent maps to 301.
 *
 * API/Feature covered:
 *   - Redirect status code selection logic.
 *
 * If this breaks:
 *   - SEO/caching semantics for redirects can regress.
 *   - First check redirect type enum-to-status mapping.
 */
BOOST_AUTO_TEST_CASE(redirect_status_selection_from_redirect_type)
{
    Link temp;
    temp.redirect_type = RedirectType::temporary;
    BOOST_TEST(redirectStatusFor(temp) == http::status::found);

    Link perm;
    perm.redirect_type = RedirectType::permanent;
    BOOST_TEST(redirectStatusFor(perm) == http::status::moved_permanently);
}
