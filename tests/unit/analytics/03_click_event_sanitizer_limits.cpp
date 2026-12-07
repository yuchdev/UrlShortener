#define BOOST_TEST_MODULE ClickEventSanitizerLimits
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/analytics/click_event_sanitizer.hpp"
using namespace url_shortener::analytics;
BOOST_AUTO_TEST_CASE(limits_and_control_strip)
{
    SanitizationLimits l;
    std::string longv(700, 'a');
    // A referrer with a very long HOST still caps at max_referrer_bytes (the
    // origin, not the path, is what survives the reduction now).
    std::string long_ref = "https://" + std::string(700, 'a') + ".test/path";
    BOOST_TEST(ClickEventSanitizer::SanitizeReferrer(long_ref, l).size()
               == 512);
    BOOST_TEST(ClickEventSanitizer::SanitizeUserAgent(longv, l).size() == 512);
    BOOST_TEST(ClickEventSanitizer::SanitizeDomain(longv, l).size() == 255);
    BOOST_TEST(ClickEventSanitizer::SanitizeDomain(" \nexa\x01mple.com\t ", l)
               == "example.com");
}

// [Unit][Analytics] Referrer reduction (defect 3, ruling c): the shared
// ReduceReferrer rule reduces an absolute http(s) referrer to its ORIGIN
// (scheme://host[:port]) - dropping userinfo, PATH, query and fragment - and
// drops anything that is not an absolute http(s) URL to the empty string.
// On failure first check: ClickEventSanitizer::ReduceReferrer / StripControl.
BOOST_AUTO_TEST_CASE(referrer_reduction_drops_credentials_query_fragment)
{
    SanitizationLimits l;
    // The exact threat-model header: credentials + token query + fragment, now
    // also the PATH (which can carry a reset/signed-URL token) is dropped.
    BOOST_TEST(ClickEventSanitizer::SanitizeReferrer(
                   "https://user:pw@cred.example/p?token=abc#frag", l)
               == "https://cred.example");
    // Reduction is idempotent and used verbatim on output paths too.
    BOOST_TEST(ClickEventSanitizer::ReduceReferrer(
                   "https://user:pw@cred.example/p?token=abc#frag")
               == "https://cred.example");
    // Grouping merges two path/query variants onto one origin key.
    BOOST_TEST(
        ClickEventSanitizer::ReduceReferrer("https://h.example/p?a=1")
        == ClickEventSanitizer::ReduceReferrer("https://h.example/q?a=2"));
    // Control bytes (TAB/CR/LF/NUL/DEL) never survive. The string literal
    // splits around the hex escapes so \x01 and \x7f do not greedily absorb the
    // next (hex-digit) characters.
    BOOST_TEST(ClickEventSanitizer::ReduceReferrer("https://h\t.ex\x01"
                                                   "ample/\x7f"
                                                   "p")
               == "https://h.example");
    // An IPv6 literal with a port is preserved; the path is dropped.
    BOOST_TEST(ClickEventSanitizer::ReduceReferrer("http://[::1]:8080/x")
               == "http://[::1]:8080");
    // The scheme and host are lower-cased.
    BOOST_TEST(ClickEventSanitizer::ReduceReferrer("HTTPS://EXAMPLE.COM/P")
               == "https://example.com");
    // Non-http(s) schemes and scheme-less tokens are DROPPED to empty (the
    // previous "kept as a token" behaviour is gone): every output surface
    // treats "" as "direct / none".
    BOOST_TEST(ClickEventSanitizer::ReduceReferrer("android-app://x?q=1")
               == "");
    BOOST_TEST(ClickEventSanitizer::ReduceReferrer("plain-token") == "");
    BOOST_TEST(ClickEventSanitizer::ReduceReferrer("about:blank") == "");
    BOOST_TEST(ClickEventSanitizer::ReduceReferrer("token=abc") == "");
    // An over-long reduced origin (long host) is still capped by
    // SanitizeReferrer.
    std::string longref = "https://" + std::string(1000, 'a') + ".example/p";
    BOOST_TEST(ClickEventSanitizer::SanitizeReferrer(longref, l).size()
               == l.max_referrer_bytes);
    // User-Agent with an embedded TAB is control-stripped at ingest.
    BOOST_TEST(ClickEventSanitizer::SanitizeUserAgent("Mozilla\t5.0", l)
               == "Mozilla5.0");
}
