#define BOOST_TEST_MODULE admin_csrf_test
#include <boost/test/unit_test.hpp>

#include <cstddef>
#include <string>

#include "url_shortener/admin/http/admin_csrf.hpp"

// Test type: unit (pure function).
// Scenario: derive/verify the admin CSRF synchronizer token (R4).
// Boundaries: wrong key, wrong session id, tampered token, empty key.
// On failure first check: OpenSSL HMAC availability and the hex encoding in
// admin_csrf.cpp.

using url_shortener::admin::deriveCsrfToken;
using url_shortener::admin::verifyCsrfToken;

namespace
{
const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
}

BOOST_AUTO_TEST_CASE(derive_is_64_hex_and_deterministic)
{
    const std::string a = deriveCsrfToken(k_key, "session-123");
    const std::string b = deriveCsrfToken(k_key, "session-123");
    BOOST_TEST(a.size() == 64U);
    BOOST_TEST(a == b);
    for (char c : a) {
        const bool hex =
            (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        BOOST_TEST(hex);
    }
}

BOOST_AUTO_TEST_CASE(verify_accepts_the_derived_token)
{
    const std::string token = deriveCsrfToken(k_key, "sid");
    BOOST_TEST(verifyCsrfToken(k_key, "sid", token));
}

BOOST_AUTO_TEST_CASE(verify_rejects_wrong_key)
{
    const std::string token = deriveCsrfToken(k_key, "sid");
    const std::string other =
        "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff";
    BOOST_TEST(!verifyCsrfToken(other, "sid", token));
}

BOOST_AUTO_TEST_CASE(verify_rejects_wrong_session)
{
    const std::string token = deriveCsrfToken(k_key, "sid");
    BOOST_TEST(!verifyCsrfToken(k_key, "other-sid", token));
}

BOOST_AUTO_TEST_CASE(verify_rejects_tampered_and_short_token)
{
    std::string token = deriveCsrfToken(k_key, "sid");
    token[0] = (token[0] == 'a') ? 'b' : 'a';
    BOOST_TEST(!verifyCsrfToken(k_key, "sid", token));
    BOOST_TEST(!verifyCsrfToken(k_key, "sid", ""));
    BOOST_TEST(!verifyCsrfToken(k_key, "sid", "deadbeef"));
}

// ADR 0004 §2 / review item 12: verification goes through the constant-time
// primitive (`CRYPTO_memcmp`, admin_csrf.cpp). An equal-length wrong token is
// the case that actually reaches the constant-time compare (a length mismatch
// short-circuits first); it, plus a shorter, a longer and an empty token, are
// all rejected.
BOOST_AUTO_TEST_CASE(verify_is_constant_time_and_rejects_all_mismatches)
{
    const std::string expected = deriveCsrfToken(k_key, "sid");
    BOOST_REQUIRE(expected.size() == 64U);

    // Equal-length but every byte wrong -> reaches CRYPTO_memcmp, rejected.
    std::string equal_len_wrong(expected.size(), '\0');
    for (std::size_t i = 0; i < expected.size(); ++i) {
        equal_len_wrong[i] = (expected[i] == '0') ? '1' : '0';
    }
    BOOST_TEST(equal_len_wrong.size() == expected.size());
    BOOST_TEST(!verifyCsrfToken(k_key, "sid", equal_len_wrong));

    // Shorter token (length short-circuit) -> rejected.
    BOOST_TEST(!verifyCsrfToken(k_key, "sid", expected.substr(0, 32)));
    // Longer token (length short-circuit) -> rejected.
    BOOST_TEST(!verifyCsrfToken(k_key, "sid", expected + "00"));
    // Empty token -> rejected.
    BOOST_TEST(!verifyCsrfToken(k_key, "sid", ""));

    // Sanity: the genuine token still verifies.
    BOOST_TEST(verifyCsrfToken(k_key, "sid", expected));
}

BOOST_AUTO_TEST_CASE(empty_key_fails_closed)
{
    // An empty key must never produce a usable/verifiable token (fail closed).
    BOOST_TEST(deriveCsrfToken("", "sid").empty());
    BOOST_TEST(!verifyCsrfToken("", "sid", ""));
    BOOST_TEST(!verifyCsrfToken("", "sid", deriveCsrfToken(k_key, "sid")));
}
