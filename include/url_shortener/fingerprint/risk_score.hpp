#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief The four coarse risk levels a fingerprint/visitor/IP can hold
 * (ADR 0004 §12; subtask 02).
 *
 * Derived from the summed @ref RiskScore total and the configured
 * @ref RiskThresholds; written server-side onto the `current_risk_level`
 * columns and the `tracking_event` row (never settable by any request field,
 * T-180).
 */
enum class RiskLevel
{
    ///< Below the medium threshold (benign).
    low,

    ///< `[medium, high)`.
    medium,

    ///< `[high, critical)`.
    high,

    ///< `>= critical` (blocking-grade).
    critical
};

/**
 * @brief Returns the canonical lowercase label of @p level
 * (`low`/`medium`/`high`/`critical`), the value stored in `current_risk_level`.
 * @param level The level enumerator.
 * @return The fixed lowercase label.
 */
std::string to_string(RiskLevel level);

/**
 * @brief The reasons the suspicion analyzer can attach to a score (subtask 02).
 *
 * Emitted in `risk_reasons[]`. A subset are **server-observed corroborating**
 * reasons (derived from the stored identity graph or the TCP peer, not the
 * client payload): @ref many_fingerprints_from_same_ip,
 * @ref many_ips_for_same_fingerprint, @ref fingerprint_regeneration_burst,
 * @ref redirect_rate_too_high, and @ref failed_redirect_burst — see
 * @ref is_server_observed. On unverified (`thumbmark`/`noop`) identity a
 * `critical` level requires at least one of these (D1 / T-204).
 */
enum class RiskReason
{
    ///< The provider classified the client as an automated bot.
    bad_bot_detected,

    ///< An anti-detect / stealth browser was detected.
    anti_detect_browser_detected,

    ///< Browser tampering detected with high confidence.
    browser_tampering_high_confidence,

    ///< Browser tampering detected with medium confidence.
    browser_tampering_medium_confidence,

    ///< The provider anomaly/ML score crossed the high band.
    high_anomaly_score,

    ///< The client appears to run inside a virtual machine.
    virtual_machine_detected,

    ///< The client is behind a VPN, proxy, Tor, relay, or datacenter range.
    vpn_proxy_tor_or_relay_detected,

    ///< The device has an unusually high stored redirect volume.
    high_activity_device,

    ///< Server-observed: many distinct fingerprints seen from the same coarse
    ///< IP for this visitor.
    many_fingerprints_from_same_ip,

    ///< Server-observed: the same fingerprint/visitor seen from many coarse
    ///< IPs.
    many_ips_for_same_fingerprint,

    ///< Server-observed: a burst of fingerprint-regeneration attempts.
    fingerprint_regeneration_burst,

    ///< Server-observed: the recent redirect rate exceeds the bound.
    redirect_rate_too_high,

    ///< Server-observed: a burst of failed redirects in the recent window.
    failed_redirect_burst,

    ///< A spike in distinct links in the recent window.
    link_spike_detected,

    ///< The user-agent and client hints are inconsistent.
    ua_client_hint_inconsistency,

    ///< The client-claimed timezone is inconsistent with the IP geo.
    timezone_ip_geo_inconsistency
};

/**
 * @brief Returns the canonical snake_case label of @p reason (the value emitted
 * in `risk_reasons[]`).
 * @param reason The reason enumerator.
 * @return The fixed snake_case label.
 */
std::string to_string(RiskReason reason);

/**
 * @brief Whether @p reason is a **server-observed corroborating** signal (not
 * derived from the client payload) for the unverified-identity cap (D1 /
 * T-204).
 * @param reason The reason enumerator.
 * @return `true` for the five server-observed reasons; `false` otherwise.
 */
bool is_server_observed(RiskReason reason);

/**
 * @brief The configurable risk-level thresholds (subtask 01's
 * `--fingerprint-risk-medium/-high/-critical`; consumed here in subtask 02).
 *
 * A score `s` maps to: `low` when `s < medium`, `medium` when
 * `medium <= s < high`, `high` when `high <= s < critical`, `critical` when
 * `s >= critical` (defaults `25/50/75`). Read from `ServerConfig::fingerprint`
 * at wiring time, never hardcoded, so the levels are tunable per environment.
 */
struct RiskThresholds
{
    ///< Minimum score for `medium` (default `25`).
    std::uint32_t medium = 25;

    ///< Minimum score for `high` (default `50`).
    std::uint32_t high = 50;

    ///< Minimum score for `critical` (default `75`).
    std::uint32_t critical = 75;
};

/**
 * @brief The point-value table and score→level mapper (subtask 02).
 *
 * Deliberately separable from @ref SuspicionAnalyzer: the analyzer decides
 * **which** reasons apply, this type owns the **point values** and the
 * threshold mapping, so each is independently testable. The point values are
 * fixed constants (a security decision — the client cannot author them, T-205);
 * only the level thresholds are configurable.
 */
class RiskScore
{
public:
    /**
     * @brief Constructs the scorer over the configured level thresholds.
     * @param thresholds The medium/high/critical cut points.
     */
    explicit RiskScore(RiskThresholds thresholds);

    /**
     * @brief The fixed point value contributed by @p reason.
     * @param reason The reason enumerator.
     * @return The reason's point value (a fixed constant).
     */
    static std::uint32_t points_for(RiskReason reason);

    /**
     * @brief Sums the point values of @p reasons, clamped to the `0..100`
     * stored range.
     * @param reasons The applicable reasons (may contain duplicates; each is
     * summed).
     * @return The total score in `[0,100]`.
     */
    std::uint32_t total(const std::vector<RiskReason>& reasons) const;

    /**
     * @brief Maps a score to its level using the configured thresholds.
     * @param score The summed score (any value; treated as `0..100`).
     * @return The mapped @ref RiskLevel.
     */
    RiskLevel level(std::uint32_t score) const;

    /**
     * @brief The configured thresholds (for inspection/tests).
     * @return A const reference to the thresholds.
     */
    const RiskThresholds& thresholds() const;

private:
    ///< The configured medium/high/critical cut points.
    RiskThresholds m_thresholds;
};

}  // namespace fingerprint
}  // namespace url_shortener
