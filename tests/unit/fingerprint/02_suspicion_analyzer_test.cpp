/**
 * @file 02_suspicion_analyzer_test.cpp
 * @brief [Unit][Fingerprint] SuspicionAnalyzer fires the correct risk reasons
 * per rule category, stays deterministic, and enforces the unverified-identity
 * cap (D1 / T-204): no single client-asserted signal alone reaches `critical`
 * on thumbmark/noop identity without a server-observed corroborating signal;
 * normal_chrome stays `low`.
 *
 * If this breaks, first check:
 *   - SuspicionAnalyzer::evaluate rule thresholds and the D1 clamp.
 *   - RiskScore point values and the default 25/50/75 level thresholds.
 *   - The fixtures under tests/fixtures/fingerprints/.
 */
#define BOOST_TEST_MODULE SuspicionAnalyzer
#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/providers/thumbmark_provider.hpp"
#include "url_shortener/fingerprint/suspicion_analyzer.hpp"

namespace fp = url_shortener::fingerprint;

namespace
{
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

/// Normalizes a fixture through the Thumbmark provider (unverified identity).
fp::ClientFingerprintEnvelope normalize_thumbmark(const std::string& fixture)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload = read_fixture(fixture);
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));
    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));
    return env;
}

bool has_reason(const fp::SuspicionResult& result, fp::RiskReason reason)
{
    return std::find(
               result.risk_reasons.begin(), result.risk_reasons.end(), reason)
        != result.risk_reasons.end();
}

fp::RiskThresholds default_thresholds()
{
    return fp::RiskThresholds {};  // 25/50/75
}
}  // namespace

/**
 * [Unit][Fingerprint][normal] normal_chrome stays low with no reasons — the
 * analyzer does not over-trigger on legitimate traffic (subtask 05 constraint).
 */
BOOST_AUTO_TEST_CASE(normal_chrome_is_low)
{
    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = normalize_thumbmark("normal_chrome.json");

    const fp::SuspicionResult result = analyzer.evaluate(ctx);
    BOOST_CHECK(result.risk_level == fp::RiskLevel::low);
    BOOST_CHECK(result.risk_reasons.empty());
}

/**
 * [Unit][Fingerprint][normal] A bot fixture fires bad_bot_detected (provider
 * signal rule).
 */
BOOST_AUTO_TEST_CASE(bad_bot_fires_reason)
{
    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = normalize_thumbmark("bad_bot_selenium.json");

    const fp::SuspicionResult result = analyzer.evaluate(ctx);
    BOOST_CHECK(has_reason(result, fp::RiskReason::bad_bot_detected));
    BOOST_CHECK(
        has_reason(result, fp::RiskReason::vpn_proxy_tor_or_relay_detected));
}

/**
 * [Unit][Fingerprint][normal] high_anomaly_score fires the anomaly reason.
 */
BOOST_AUTO_TEST_CASE(high_anomaly_fires_reason)
{
    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = normalize_thumbmark("high_anomaly_score.json");

    const fp::SuspicionResult result = analyzer.evaluate(ctx);
    BOOST_CHECK(has_reason(result, fp::RiskReason::high_anomaly_score));
    BOOST_CHECK(has_reason(result, fp::RiskReason::virtual_machine_detected));
}

/**
 * [Unit][Fingerprint][normal] The anti_detect_browser fixture fires both the
 * anti-detect reason and high-confidence tampering (its documented reasons per
 * subtask 05 req 3); it stays below critical on unverified identity (D1).
 */
BOOST_AUTO_TEST_CASE(anti_detect_fixture_fires_its_reasons)
{
    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = normalize_thumbmark("anti_detect_browser.json");

    const fp::SuspicionResult result = analyzer.evaluate(ctx);
    BOOST_CHECK(
        has_reason(result, fp::RiskReason::anti_detect_browser_detected));
    BOOST_CHECK(
        has_reason(result, fp::RiskReason::browser_tampering_high_confidence));
    // Unverified identity with no server-observed signal cannot reach critical.
    BOOST_CHECK(result.risk_level != fp::RiskLevel::critical);
}

/**
 * [Unit][Fingerprint][edge] A local-consistency reason comes from the stored
 * counters, not the payload: many IPs for one visitor fires
 * many_ips_for_same_fingerprint.
 */
BOOST_AUTO_TEST_CASE(many_ips_from_context_fires_reason)
{
    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = normalize_thumbmark("many_ips_same_visitor.json");
    ctx.visitor_known_ip_count = 8;

    const fp::SuspicionResult result = analyzer.evaluate(ctx);
    BOOST_CHECK(
        has_reason(result, fp::RiskReason::many_ips_for_same_fingerprint));
}

/**
 * [Unit][Fingerprint][edge] Many fingerprints for one visitor fires
 * many_fingerprints_from_same_ip from the stored counter.
 */
BOOST_AUTO_TEST_CASE(many_fingerprints_from_context_fires_reason)
{
    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = normalize_thumbmark("many_fingerprints_same_ip.json");
    ctx.visitor_known_fingerprint_count = 8;

    const fp::SuspicionResult result = analyzer.evaluate(ctx);
    BOOST_CHECK(
        has_reason(result, fp::RiskReason::many_fingerprints_from_same_ip));
}

/**
 * [Unit][Fingerprint][invalid] D1 / T-204: a forged payload asserting every
 * strong client signal cannot by itself reach `critical` on thumbmark identity
 * — the level is capped at `high` with no server-observed reason — but reaches
 * `critical` once a server-observed signal is present.
 */
BOOST_AUTO_TEST_CASE(unverified_identity_capped_without_server_signal)
{
    fp::ThumbmarkProvider provider;
    fp::FingerprintProviderInput input;
    input.raw_payload =
        R"({"visitor_id":"forged","fingerprint":"forged","bot":true,)"
        R"("anti_detect_browser":true,"tampering":true,)"
        R"("tampering_confidence":0.9,"anomaly_score":0.95,)"
        R"("virtual_machine":true})";
    fp::ProviderOutcome outcome;
    std::string error;
    BOOST_REQUIRE(provider.produce(input, &outcome, &error));
    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    fp::SuspicionAnalyzer analyzer(default_thresholds());

    fp::SuspicionContext ctx;
    ctx.envelope = env;
    const fp::SuspicionResult capped = analyzer.evaluate(ctx);
    // Score saturates to 100 but the level is clamped to high (no
    // corroboration).
    BOOST_CHECK_EQUAL(capped.risk_score, 100u);
    BOOST_CHECK(capped.risk_level == fp::RiskLevel::high);

    // Add a server-observed signal: now critical is allowed.
    ctx.recent_redirect_rate = 20;
    const fp::SuspicionResult corroborated = analyzer.evaluate(ctx);
    BOOST_CHECK(
        has_reason(corroborated, fp::RiskReason::redirect_rate_too_high));
    BOOST_CHECK(corroborated.risk_level == fp::RiskLevel::critical);
}

/**
 * [Unit][Fingerprint][edge] A server-verified Fingerprint Pro result is exempt
 * from the unverified-identity cap: the same strong signals reach `critical`.
 */
BOOST_AUTO_TEST_CASE(verified_pro_reaches_critical)
{
    fp::ProviderOutcome outcome;
    outcome.provider = fp::FingerprintProvider::fingerprint_pro;
    outcome.raw_payload = R"({"visitor_id":"v","fingerprint":"f","bot":true,)"
                          R"("anti_detect_browser":true,"tampering":true,)"
                          R"("tampering_confidence":0.9,"anomaly_score":0.95})";
    outcome.pro_verified = true;
    outcome.confidence_ceiling = fp::k_pro_verified_confidence_ceiling;
    outcome.verified_confidence = 0.97;

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    std::string error;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));

    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = env;
    const fp::SuspicionResult result = analyzer.evaluate(ctx);
    BOOST_CHECK(result.risk_level == fp::RiskLevel::critical);
}

/**
 * [Unit][Fingerprint][invalid] Close-review H2: a client-asserted
 * `fingerprint_pro` (verification keyed, NOT the label) with every strong
 * client signal but no server verification carries `pro_verified == false` and
 * is capped at `high` — it cannot reach `critical` on client signals alone,
 * exactly like thumbmark/noop. This is the bypass the fix closes.
 */
BOOST_AUTO_TEST_CASE(unverified_pro_label_capped_without_server_signal)
{
    fp::ProviderOutcome outcome;
    outcome.provider = fp::FingerprintProvider::fingerprint_pro;
    outcome.raw_payload =
        R"({"visitor_id":"forged","fingerprint":"forged","bot":true,)"
        R"("anti_detect_browser":true,"tampering":true,)"
        R"("tampering_confidence":0.9,"anomaly_score":0.95,)"
        R"("virtual_machine":true})";
    // The worker stamps a client-asserted Pro payload as unverified this run.
    outcome.pro_verified = false;
    outcome.confidence_ceiling = fp::k_pro_unverified_confidence_ceiling;

    fp::FingerprintNormalizer normalizer;
    fp::ClientFingerprintEnvelope env;
    std::string error;
    BOOST_REQUIRE(normalizer.normalize(outcome, &env, &error));
    BOOST_REQUIRE(!env.pro_verified);

    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = env;
    const fp::SuspicionResult capped = analyzer.evaluate(ctx);
    BOOST_CHECK_EQUAL(capped.risk_score, 100u);
    BOOST_CHECK(capped.risk_level == fp::RiskLevel::high);

    // A server-observed signal lifts the cap even for the unverified Pro label.
    ctx.recent_redirect_rate = 20;
    const fp::SuspicionResult corroborated = analyzer.evaluate(ctx);
    BOOST_CHECK(
        has_reason(corroborated, fp::RiskReason::redirect_rate_too_high));
    BOOST_CHECK(corroborated.risk_level == fp::RiskLevel::critical);
}

/**
 * [Unit][Fingerprint][normal] Determinism: identical inputs produce identical
 * output across repeated calls (requirement 4).
 */
BOOST_AUTO_TEST_CASE(evaluation_is_deterministic)
{
    fp::SuspicionAnalyzer analyzer(default_thresholds());
    fp::SuspicionContext ctx;
    ctx.envelope = normalize_thumbmark("anti_detect_browser.json");
    ctx.visitor_known_ip_count = 6;

    const fp::SuspicionResult a = analyzer.evaluate(ctx);
    const fp::SuspicionResult b = analyzer.evaluate(ctx);
    BOOST_CHECK_EQUAL(a.risk_score, b.risk_score);
    BOOST_CHECK(a.risk_level == b.risk_level);
    BOOST_CHECK(a.risk_reasons == b.risk_reasons);
}
