/**
 * @file 06_fingerprint_pro_no_egress_test.cpp
 * @brief [Unit][Fingerprint] T-216 / standing requirement 15: this milestone
 * constructs no outbound socket or HTTP client for the Fingerprint Pro path. A
 * structural guard proves the fingerprint module names no networking primitive,
 * and a behavioral case proves the Pro provider resolves entirely through the
 * injected IFingerprintProClient (the fixture), never a live client.
 *
 * If this breaks, first check:
 *   - A new #include of boost/asio, boost/beast, a socket header, or curl in
 *     src/fingerprint/ or include/url_shortener/fingerprint/ (a future
 *     HttpFingerprintProClient must be a separate, off-by-default seam, not
 *     wired into the module scanned here).
 *   - FingerprintProProvider still takes an injected IFingerprintProClient&.
 */
#define BOOST_TEST_MODULE FingerprintProNoEgress
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "support/fixture_fingerprint_pro_client.hpp"
#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/providers/fingerprint_pro_provider.hpp"

namespace fp = url_shortener::fingerprint;
namespace fs = std::filesystem;

namespace
{

/// @brief The project source root, or empty when SOURCE_DIR is not defined
/// (a direct, non-CTest run), in which case the structural case skips.
fs::path source_root()
{
#ifdef SOURCE_DIR
    return fs::path(SOURCE_DIR);
#else
    return {};
#endif
}

std::string read_file(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/// @brief Collects every regular file under @p dir with an extension in @p
/// exts.
std::vector<fs::path> files_under(const fs::path& dir,
                                  const std::vector<std::string>& exts)
{
    std::vector<fs::path> out;
    if (!fs::exists(dir)) {
        return out;
    }
    for (const auto& entry : fs::recursive_directory_iterator(dir)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::string ext = entry.path().extension().string();
        for (const auto& want : exts) {
            if (ext == want) {
                out.push_back(entry.path());
                break;
            }
        }
    }
    return out;
}

std::string read_fixture(const std::string& name)
{
    const std::string path = std::string(FINGERPRINT_FIXTURE_DIR) + "/" + name;
    std::ifstream file(path, std::ios::binary);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(file),
                          "could not open fixture: " << path);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

}  // namespace

BOOST_AUTO_TEST_SUITE(fingerprint_pro_no_egress)

// The fingerprint module (src/fingerprint + include/url_shortener/fingerprint)
// names no networking primitive: no asio/beast, socket header, resolver,
// connect, TLS client call, or curl. This structurally proves that selecting
// `--fingerprint-provider=fingerprint_pro` constructs no outbound HTTP client /
// socket this milestone (T-216).
BOOST_AUTO_TEST_CASE(fingerprint_module_names_no_networking_primitive)
{
    const fs::path root = source_root();
    if (root.empty()) {
        BOOST_TEST_MESSAGE("SOURCE_DIR not defined; skipping (run via CTest)");
        return;
    }

    std::vector<fs::path> sources =
        files_under(root / "src" / "fingerprint", {".cpp", ".hpp"});
    const std::vector<fs::path> headers = files_under(
        root / "include" / "url_shortener" / "fingerprint", {".hpp"});
    sources.insert(sources.end(), headers.begin(), headers.end());
    BOOST_REQUIRE_MESSAGE(!sources.empty(),
                          "no fingerprint sources found under " << root);

    static const std::vector<std::string_view> k_networking_tokens = {
        "boost/asio",
        "boost/beast",
        "asio::",
        "sys/socket.h",
        "netinet/",
        "arpa/inet.h",
        "winsock",
        "tcp::socket",
        "ip::tcp",
        "async_connect",
        "resolver",
        "SSL_connect",
        "curl_easy",
        "<curl/"};

    for (const auto& file : sources) {
        const std::string text = read_file(file);
        for (const std::string_view token : k_networking_tokens) {
            BOOST_TEST(text.find(token) == std::string::npos,
                       "networking primitive '"
                           << token << "' found in " << file.filename().string()
                           << " (T-216: no outbound client this milestone)");
        }
    }
}

// The Fingerprint Pro provider resolves a verification entirely through the
// injected IFingerprintProClient (the fixture over local JSON files), never a
// live/outbound client - the only Pro seam this milestone.
BOOST_AUTO_TEST_CASE(pro_path_uses_the_injected_fixture_client_only)
{
    url_shortener::fingerprint::testing::FixtureFingerprintProClient client(
        FINGERPRINT_FIXTURE_DIR);
    fp::FingerprintProProvider provider(client);

    fp::FingerprintProviderInput input;
    input.raw_payload = read_fixture("normal_chrome.json");
    input.provider_request_id = "ok";  // -> pro_verification_ok.json (local)
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));
    BOOST_CHECK(outcome.pro_verified);
    BOOST_CHECK(outcome.provider == fp::FingerprintProvider::fingerprint_pro);

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));
    BOOST_CHECK(env.provider == fp::FingerprintProvider::fingerprint_pro);
}

BOOST_AUTO_TEST_SUITE_END()
