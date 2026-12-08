/**
 * @file 03_risk_score_test.cpp
 * @brief [Unit][Fingerprint] RiskScore maps totals to levels at each configured
 * boundary, sums fixed point values (clamped to 100), and honours threshold
 * overrides (same score -> different level), independently of the analyzer.
 *
 * If this breaks, first check:
 *   - RiskScore::level boundary comparisons (>= medium/high/critical).
 *   - RiskScore::points_for values and total() clamp at 100.
 */
#define BOOST_TEST_MODULE RiskScore
#include <vector>

#include <boost/test/unit_test.hpp>

#include "url_shortener/fingerprint/risk_score.hpp"

namespace fp = url_shortener::fingerprint;

/**
 * [Unit][Fingerprint][boundary] Default thresholds (25/50/75) map scores to
 * levels at each boundary: 24/25, 49/50, 74/75.
 */
BOOST_AUTO_TEST_CASE(default_threshold_boundaries)
{
    const fp::RiskScore scorer(fp::RiskThresholds {});
    BOOST_CHECK(scorer.level(0) == fp::RiskLevel::low);
    BOOST_CHECK(scorer.level(24) == fp::RiskLevel::low);
    BOOST_CHECK(scorer.level(25) == fp::RiskLevel::medium);
    BOOST_CHECK(scorer.level(49) == fp::RiskLevel::medium);
    BOOST_CHECK(scorer.level(50) == fp::RiskLevel::high);
    BOOST_CHECK(scorer.level(74) == fp::RiskLevel::high);
    BOOST_CHECK(scorer.level(75) == fp::RiskLevel::critical);
    BOOST_CHECK(scorer.level(100) == fp::RiskLevel::critical);
}

/**
 * [Unit][Fingerprint][normal] total() sums the fixed point table and clamps the
 * sum to 100.
 */
BOOST_AUTO_TEST_CASE(total_sums_and_clamps)
{
    const fp::RiskScore scorer(fp::RiskThresholds {});
    const std::vector<fp::RiskReason> two = {
        fp::RiskReason::bad_bot_detected,
        fp::RiskReason::vpn_proxy_tor_or_relay_detected};
    BOOST_CHECK_EQUAL(scorer.total(two), 60u);  // 40 + 20

    const std::vector<fp::RiskReason> many = {
        fp::RiskReason::bad_bot_detected,
        fp::RiskReason::anti_detect_browser_detected,
        fp::RiskReason::browser_tampering_high_confidence,
        fp::RiskReason::high_anomaly_score,
        fp::RiskReason::virtual_machine_detected};
    BOOST_CHECK_EQUAL(scorer.total(many), 100u);  // 170 clamped to 100

    BOOST_CHECK_EQUAL(scorer.total({}), 0u);
}

/**
 * [Unit][Fingerprint][normal] points_for returns the pinned draft values.
 */
BOOST_AUTO_TEST_CASE(points_for_pinned_values)
{
    BOOST_CHECK_EQUAL(
        fp::RiskScore::points_for(fp::RiskReason::bad_bot_detected), 40u);
    BOOST_CHECK_EQUAL(
        fp::RiskScore::points_for(fp::RiskReason::anti_detect_browser_detected),
        40u);
    BOOST_CHECK_EQUAL(fp::RiskScore::points_for(
                          fp::RiskReason::browser_tampering_high_confidence),
                      35u);
    BOOST_CHECK_EQUAL(fp::RiskScore::points_for(
                          fp::RiskReason::browser_tampering_medium_confidence),
                      20u);
    BOOST_CHECK_EQUAL(fp::RiskScore::points_for(
                          fp::RiskReason::fingerprint_regeneration_burst),
                      30u);
}

/**
 * [Unit][Fingerprint][edge] Threshold overrides change the level for the same
 * score (proves the thresholds are configurable, not hardcoded).
 */
BOOST_AUTO_TEST_CASE(threshold_override_changes_level)
{
    const fp::RiskScore defaults(fp::RiskThresholds {});
    BOOST_CHECK(defaults.level(25) == fp::RiskLevel::medium);

    fp::RiskThresholds tight;
    tight.medium = 10;
    tight.high = 20;
    tight.critical = 30;
    const fp::RiskScore tuned(tight);
    // The same score (25) is now `high` under the tighter thresholds.
    BOOST_CHECK(tuned.level(25) == fp::RiskLevel::high);
}

/**
 * [Unit][Fingerprint][normal] Level and reason labels serialize to their fixed
 * wire strings.
 */
BOOST_AUTO_TEST_CASE(labels_are_canonical)
{
    BOOST_CHECK_EQUAL(fp::to_string(fp::RiskLevel::critical), "critical");
    BOOST_CHECK_EQUAL(fp::to_string(fp::RiskReason::bad_bot_detected),
                      "bad_bot_detected");
    BOOST_CHECK(fp::is_server_observed(fp::RiskReason::redirect_rate_too_high));
    BOOST_CHECK(!fp::is_server_observed(fp::RiskReason::bad_bot_detected));
}
