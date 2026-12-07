// Fixture realism lint (threat model standing requirement 16 / T-182).
//
// Scenario: every JSON file under the fingerprint fixtures directory (and any
// tracking fixture directory) must use ONLY RFC 5737 / RFC 3849 documentation
// values and clearly-fake identifiers, so a fixture can never embed a real IP,
// host, provider id, or a 64-hex hash that would leak PII or look like a live
// identity hash.
//
// Boundaries: this is a text lint over the fixture files plus an in-memory
// self-test proving the lint actually rejects a bad sample (negative control) and
// accepts a good one (positive control). It does not parse full JSON; it scans
// for IP literals, host/domain tokens, 64-hex runs, and the id-field prefixes.
//
// On failure first check: a newly added/edited fixture that introduced a real
// IP (outside 192.0.2.0/24, 198.51.100.0/24, 203.0.113.0/24, 2001:db8::/32), a
// non-example host, a 64-hex string, or an id without the fake `fp-`/`req-`
// prefix. Fix the fixture, not the lint.

#define BOOST_TEST_MODULE FixtureRealismLint
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <url_shortener/core/utils.hpp>

namespace fs = std::filesystem;

namespace
{

/// @brief Whether an `a.b.c` IPv4 /24 prefix is an RFC 5737 documentation range.
bool is_doc_ipv4_prefix(int a, int b, int c)
{
    return (a == 192 && b == 0 && c == 2)        // 192.0.2.0/24
        || (a == 198 && b == 51 && c == 100)     // 198.51.100.0/24
        || (a == 203 && b == 0 && c == 113);     // 203.0.113.0/24
}

/// @brief Lowercases an ASCII string (for host comparisons).
std::string lower(std::string s)
{
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

/// @brief Whether @p host is `example.com`/`.org`/`.net` or a subdomain of one.
bool is_example_host(const std::string& host)
{
    const std::string h = lower(host);
    for (const char* base : {"example.com", "example.org", "example.net"}) {
        const std::string b = base;
        if (h == b || (h.size() > b.size() + 1
                       && h.compare(h.size() - b.size() - 1, b.size() + 1,
                                    "." + b)
                           == 0))
        {
            return true;
        }
    }
    return false;
}

/// @brief Whether @p id uses the fixtures' clearly-fake naming scheme
/// (`fp-`/`req-`/`j-` prefixes).
bool is_fake_id(const std::string& id)
{
    return id.rfind("fp-", 0) == 0 || id.rfind("req-", 0) == 0
        || id.rfind("vis-", 0) == 0 || id.rfind("j-", 0) == 0;
}

/**
 * @brief Lints one fixture's raw text; returns `true` when clean, else fills
 * @p reason with a value-free failure description.
 */
bool lint_fixture_text(const std::string& text, std::string* reason)
{
    // (d) No 64-hex run (would look like a real identity hash; no fixture
    //     should carry one).
    {
        static const std::regex hex64(R"((^|[^0-9A-Fa-f])[0-9A-Fa-f]{64}([^0-9A-Fa-f]|$))");
        if (std::regex_search(text, hex64)) {
            *reason = "contains a 64-hex string (looks like an identity hash)";
            return false;
        }
    }
    // (a) Every IPv4 literal must be an RFC 5737 documentation address.
    {
        static const std::regex ipv4(
            R"((\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3}))");
        for (auto it = std::sregex_iterator(text.begin(), text.end(), ipv4);
             it != std::sregex_iterator(); ++it)
        {
            const int a = std::stoi((*it)[1].str());
            const int b = std::stoi((*it)[2].str());
            const int c = std::stoi((*it)[3].str());
            if (!is_doc_ipv4_prefix(a, b, c)) {
                *reason = "contains a non-documentation IPv4 literal";
                return false;
            }
        }
    }
    // (a) Every IPv6-looking literal must be in 2001:db8::/32.
    {
        static const std::regex ipv6(R"(([0-9A-Fa-f]{1,4}:){2,}[0-9A-Fa-f:]*)");
        for (auto it = std::sregex_iterator(text.begin(), text.end(), ipv6);
             it != std::sregex_iterator(); ++it)
        {
            const std::string tok = lower(it->str());
            if (tok.rfind("2001:db8", 0) != 0) {
                *reason = "contains a non-documentation IPv6 literal";
                return false;
            }
        }
    }
    // (b) Every host/domain token must be an example.* host. Numeric tokens
    //     (e.g. version "120.0.0") never match because the final label must be
    //     alphabetic.
    {
        static const std::regex domain(
            R"(([A-Za-z0-9-]+\.)+[A-Za-z]{2,})");
        for (auto it = std::sregex_iterator(text.begin(), text.end(), domain);
             it != std::sregex_iterator(); ++it)
        {
            if (!is_example_host(it->str())) {
                *reason = "contains a non-example host/domain token";
                return false;
            }
        }
    }
    // (c) Identifier fields, when present, use the fake naming scheme.
    for (const char* field : {"visitor_id", "fingerprint", "request_id"}) {
        const auto value = url_shortener::extractJsonStringField(text, field);
        if (value.has_value() && !value->empty() && !is_fake_id(*value)) {
            *reason = std::string("id field '") + field
                + "' is not a clearly-fake id";
            return false;
        }
    }
    return true;
}

/// @brief Reads a whole file into a string.
std::string read_file(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/// @brief Lints every *.json fixture under @p dir (no-op when the dir is absent).
void lint_dir(const fs::path& dir, int* checked)
{
    if (!fs::exists(dir)) {
        return;
    }
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (!entry.is_regular_file()
            || entry.path().extension() != ".json")
        {
            continue;
        }
        std::string reason;
        const bool clean = lint_fixture_text(read_file(entry.path()), &reason);
        BOOST_TEST(clean,
                   "fixture " << entry.path().filename().string()
                              << " failed realism lint: " << reason);
        ++(*checked);
    }
}

}  // namespace

BOOST_AUTO_TEST_SUITE(fixture_realism_lint)

BOOST_AUTO_TEST_CASE(all_fingerprint_fixtures_are_documentation_only)
{
    int checked = 0;
    lint_dir(fs::path(FINGERPRINT_FIXTURE_DIR), &checked);
#ifdef TRACKING_FIXTURE_DIR
    lint_dir(fs::path(TRACKING_FIXTURE_DIR), &checked);
#endif
    BOOST_TEST(checked > 0,
               "expected at least one fixture under the fixtures directory");
}

BOOST_AUTO_TEST_CASE(lint_rejects_bad_samples)
{
    // Negative control: each crafted in-memory sample must be rejected. Built in
    // memory, never written to disk, so the lint's own corpus stays clean.
    std::string reason;
    BOOST_TEST(!lint_fixture_text(R"({"x":"10.1.2.3"})", &reason));
    BOOST_TEST(!lint_fixture_text(R"({"x":"8.8.8.8"})", &reason));
    BOOST_TEST(!lint_fixture_text(R"({"r":"https://evil.example.attacker.com/"})",
                                  &reason));
    BOOST_TEST(!lint_fixture_text(R"({"r":"https://notexample.org/"})", &reason));
    BOOST_TEST(!lint_fixture_text(
        R"({"h":"abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"})",
        &reason));
    BOOST_TEST(!lint_fixture_text(R"({"ip":"2001:4860:4860::8888"})", &reason));
    BOOST_TEST(!lint_fixture_text(R"({"visitor_id":"real-user-42"})", &reason));
}

BOOST_AUTO_TEST_CASE(lint_accepts_good_samples)
{
    // Positive control: documentation-only values pass.
    std::string reason;
    BOOST_TEST(lint_fixture_text(R"({"x":"192.0.2.17"})", &reason));
    BOOST_TEST(lint_fixture_text(R"({"x":"203.0.113.9"})", &reason));
    BOOST_TEST(lint_fixture_text(R"({"ip":"2001:db8:abcd::1"})", &reason));
    BOOST_TEST(lint_fixture_text(R"({"r":"https://example.com/path"})", &reason));
    BOOST_TEST(lint_fixture_text(
        R"({"visitor_id":"fp-vis-0001","fingerprint":"fp-print-0001","request_id":"req-0001","v":120})",
        &reason));
}

BOOST_AUTO_TEST_SUITE_END()
