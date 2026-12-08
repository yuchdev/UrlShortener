/**
 * @file 01_fingerprint_normalizer_test.cpp
 * @brief [Unit][Fingerprint] FingerprintNormalizer projects each provider's raw
 * payload onto the one ClientFingerprintEnvelope shape, enforcing the 18-name
 * allowlist, numeric clamps, control-strip/length caps, the parse bounds, the
 * raw-value (never `*_hash`) contract (G1/T-206), and the Fingerprint Pro
 * fixture verification path (T-216).
 *
 * If this breaks, first check:
 *   - FingerprintNormalizer::normalize field reads and the allowlist
 * projection.
 *   - The provider confidence ceilings (thumbmark 0.5, pro verified 1.0).
 *   - The fixtures under tests/fixtures/fingerprints/
 * (FINGERPRINT_FIXTURE_DIR).
 */
#define BOOST_TEST_MODULE FingerprintNormalizer
#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>

#include <boost/test/unit_test.hpp>

#include "support/fixture_fingerprint_pro_client.hpp"
#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/providers/fingerprint_pro_provider.hpp"
#include "url_shortener/fingerprint/providers/noop_fingerprint_provider.hpp"
#include "url_shortener/fingerprint/providers/thumbmark_provider.hpp"

namespace fp = url_shortener::fingerprint;

namespace
{
/// Reads a fixture file into a string (absolute path via
/// FINGERPRINT_FIXTURE_DIR).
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

/// Finds a persisted signal value by name, or empty when absent.
std::string signal_value(const fp::ClientFingerprintEnvelope& env,
                         const std::string& name)
{
    for (const auto& row : env.persisted_signals) {
        if (row.name == name) {
            return row.value;
        }
    }
    return std::string();
}

bool has_signal(const fp::ClientFingerprintEnvelope& env,
                const std::string& name)
{
    for (const auto& row : env.persisted_signals) {
        if (row.name == name) {
            return true;
        }
    }
    return false;
}
}  // namespace

/**
 * [Unit][Fingerprint][normal] Normal Chrome via Thumbmark normalizes into a
 * well-formed envelope with the raw identifier values and clamped signals.
 */
BOOST_AUTO_TEST_CASE(thumbmark_normal_chrome_normalizes)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload = read_fixture("normal_chrome.json");
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    BOOST_CHECK(env.provider == fp::FingerprintProvider::thumbmark);
    BOOST_CHECK_EQUAL(env.visitor_id_value, "fp-vis-normal-0001");
    BOOST_CHECK_EQUAL(env.fingerprint_value, "fp-print-normal-0001");
    // Thumbmark caps confidence at its ceiling (0.5), strictly below a verified
    // Pro result even though the payload claimed 0.9 (D1 / T-204).
    BOOST_CHECK_CLOSE(env.confidence, 0.5, 1e-9);
    BOOST_CHECK(!env.signals.bot);
    BOOST_CHECK_EQUAL(signal_value(env, "bot"), "0");
    BOOST_CHECK_EQUAL(signal_value(env, "browser_family"), "Chrome");
}

/**
 * [Unit][Fingerprint][edge] The noop provider yields a minimal, zero-confidence
 * envelope (requirement 4) with no raw identifiers.
 */
BOOST_AUTO_TEST_CASE(noop_yields_minimal_envelope)
{
    fp::NoopFingerprintProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload = read_fixture("normal_chrome.json");  // ignored by noop
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    BOOST_CHECK(env.provider == fp::FingerprintProvider::noop);
    BOOST_CHECK(env.visitor_id_value.empty());
    BOOST_CHECK(env.fingerprint_value.empty());
    BOOST_CHECK_CLOSE(env.confidence, 0.0, 1e-9);
}

/**
 * [Unit][Fingerprint][mock] A verified Fingerprint Pro result (fixture client)
 * reaches full confidence and uses the provider's authoritative visitor id; no
 * outbound HTTP is constructed (T-216).
 */
BOOST_AUTO_TEST_CASE(fingerprint_pro_verified_is_authoritative)
{
    url_shortener::fingerprint::testing::FixtureFingerprintProClient client(
        FINGERPRINT_FIXTURE_DIR);
    fp::FingerprintProProvider provider(client);

    fp::FingerprintProviderInput input;
    input.raw_payload = read_fixture("normal_chrome.json");
    input.provider_request_id = "ok";  // -> pro_verification_ok.json
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));
    BOOST_CHECK(outcome.pro_verified);

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    BOOST_CHECK(env.provider == fp::FingerprintProvider::fingerprint_pro);
    // Authoritative verified visitor id overrides the client-claimed value.
    BOOST_CHECK_EQUAL(env.visitor_id_value, "fp-pro-vis-ok-0007");
    BOOST_CHECK_CLOSE(env.confidence, 0.97, 1e-6);
}

/**
 * [Unit][Fingerprint][mock] An unverified Fingerprint Pro response (error
 * fixture) degrades to the unverified confidence ceiling (0.5), never full
 * trust.
 */
BOOST_AUTO_TEST_CASE(fingerprint_pro_unverified_degrades)
{
    url_shortener::fingerprint::testing::FixtureFingerprintProClient client(
        FINGERPRINT_FIXTURE_DIR);
    fp::FingerprintProProvider provider(client);

    fp::FingerprintProviderInput input;
    input.raw_payload = read_fixture("normal_chrome.json");
    input.provider_request_id = "error";  // -> pro_verification_error.json
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));
    BOOST_CHECK(!outcome.pro_verified);

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));
    // Parsed confidence 0.9 capped by the unverified ceiling 0.5.
    BOOST_CHECK_CLOSE(env.confidence, 0.5, 1e-9);
}

/**
 * [Unit][Fingerprint][invalid] A client-supplied `*_hash` field is ignored: the
 * envelope carries only the raw identifier values, never a client hash
 * (G1 / T-206).
 */
BOOST_AUTO_TEST_CASE(client_hash_fields_are_ignored)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload =
        R"({"visitor_id":"raw-vis","fingerprint":"raw-fp",)"
        R"("fingerprint_hash":"deadbeefdeadbeef","visitor_id_hash":"cafecafe",)"
        R"("ip_hash":"0badf00d","confidence":0.4})";
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    BOOST_CHECK_EQUAL(env.visitor_id_value, "raw-vis");
    BOOST_CHECK_EQUAL(env.fingerprint_value, "raw-fp");
    // No persisted signal is a hash and no field holds the client hash.
    BOOST_CHECK(env.visitor_id_value != "deadbeefdeadbeef");
    BOOST_CHECK(env.fingerprint_value != "deadbeefdeadbeef");
    BOOST_CHECK(!has_signal(env, "fingerprint_hash"));
    BOOST_CHECK(!has_signal(env, "visitor_id_hash"));
    BOOST_CHECK(!has_signal(env, "ip_hash"));
}

/**
 * [Unit][Fingerprint][invalid] An off-allowlist signal name is dropped (never
 * persisted); an out-of-range numeric is clamped to its domain (T-205).
 */
BOOST_AUTO_TEST_CASE(off_allowlist_dropped_and_numeric_clamped)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload =
        R"({"visitor_id":"v","fingerprint":"f","anomaly_score":9.5,)"
        R"("tampering_confidence":-3.0,"evil_signal":"x","bot":true})";
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    BOOST_CHECK(!has_signal(env, "evil_signal"));
    BOOST_CHECK_CLOSE(env.signals.anomaly_score, 1.0, 1e-9);  // clamped up
    BOOST_CHECK_CLOSE(
        env.signals.tampering_confidence, 0.0, 1e-9);  // clamped down
    BOOST_CHECK(env.signals.bot);
}

/**
 * [Unit][Fingerprint][invalid] A persisted signal value is control-stripped and
 * length-capped to k_max_signal_value_bytes (G4 / T-205).
 */
BOOST_AUTO_TEST_CASE(signal_value_control_stripped_and_capped)
{
    fp::ThumbmarkProvider provider;
    const std::string long_family(500, 'a');
    fp::FingerprintProviderInput input;
    input.raw_payload = std::string(R"({"visitor_id":"v","browser_family":")")
        + "Chr\\u0007ome" + long_family + R"("})";
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    const std::string value = signal_value(env, "browser_family");
    BOOST_CHECK_LE(value.size(),
                   fp::FingerprintNormalizer::k_max_signal_value_bytes);
    BOOST_CHECK(value.find('\x07') == std::string::npos);
}

/**
 * [Unit][Fingerprint][invalid] A malformed payload is dropped (normalize fails)
 * without echoing payload content in the error.
 */
BOOST_AUTO_TEST_CASE(malformed_payload_dropped)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload =
        R"({"visitor_id": )";  // truncated / not an object close
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    std::string normalize_error;
    BOOST_CHECK(!normalizer.normalize(outcome, &env, &normalize_error));
    BOOST_CHECK(!normalize_error.empty());
    // The error is a values-free scan code, never the payload text.
    BOOST_CHECK(normalize_error.find("visitor_id") == std::string::npos);
}

/**
 * [Unit][Fingerprint][normal] `browser_major_version` sent as a JSON NUMBER
 * (the canonical fixture wire form) is persisted as canonical decimal text,
 * not silently dropped (Defect C regression).
 */
BOOST_AUTO_TEST_CASE(browser_major_version_number_is_persisted_as_text)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload = read_fixture("normal_chrome.json");  // carries 120
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    BOOST_CHECK_EQUAL(env.signals.browser_major_version, "120");
    BOOST_CHECK(has_signal(env, "browser_major_version"));
    BOOST_CHECK_EQUAL(signal_value(env, "browser_major_version"), "120");
}

/**
 * [Unit][Fingerprint][normal] `browser_major_version` sent as a short
 * digit-only STRING is accepted and canonicalised to the same decimal text
 * (Defect C).
 */
BOOST_AUTO_TEST_CASE(browser_major_version_digit_string_is_accepted)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload = R"({"visitor_id":"v","browser_major_version":"119"})";
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    BOOST_CHECK_EQUAL(signal_value(env, "browser_major_version"), "119");
}

/**
 * [Unit][Fingerprint][invalid] A non-integer `browser_major_version` (negative,
 * fractional, or non-digit text) is dropped, never stored as a free-form string
 * (Defect C).
 */
BOOST_AUTO_TEST_CASE(browser_major_version_non_integer_is_dropped)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintNormalizer normalizer;

    for (const char* payload :
         {R"({"visitor_id":"v","browser_major_version":"12a"})",
          R"({"visitor_id":"v","browser_major_version":-5})",
          R"({"visitor_id":"v","browser_major_version":120.5})"})
    {
        fp::FingerprintProviderInput input;
        input.raw_payload = payload;
        fp::ProviderOutcome outcome;
        std::string error;
        BOOST_REQUIRE(provider.produce(input, &outcome, &error));

        fp::ClientFingerprintEnvelope env;
        BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));
        BOOST_CHECK(env.signals.browser_major_version.empty());
        BOOST_CHECK(!has_signal(env, "browser_major_version"));
    }
}
