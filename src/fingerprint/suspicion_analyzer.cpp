#include "url_shortener/fingerprint/suspicion_analyzer.hpp"

namespace url_shortener
{
namespace fingerprint
{

namespace
{

// Deterministic rule thresholds (fixed constants, never client-settable). Only
// the risk-LEVEL thresholds are configurable (RiskThresholds); these rule
// trigger points are pinned here so identical inputs always score identically.

///< Tampering confidence above this is "high confidence".
constexpr double k_tampering_high_confidence = 0.8;

///< Tampering confidence at/above this (and <= high) is "medium confidence".
constexpr double k_tampering_medium_confidence = 0.5;

///< Anomaly score strictly above this fires the high-anomaly reason.
constexpr double k_anomaly_high = 0.8;

///< Distinct fingerprints for a visitor at/above this fires
///< many_fingerprints_from_same_ip.
constexpr std::uint64_t k_many_fingerprints = 5;

///< Distinct IPs for a visitor at/above this fires
///< many_ips_for_same_fingerprint.
constexpr std::uint64_t k_many_ips = 5;

///< Regeneration attempts at/above this fires fingerprint_regeneration_burst.
constexpr std::uint64_t k_regeneration_burst = 3;

///< Recent redirect rate at/above this fires redirect_rate_too_high.
constexpr std::uint32_t k_redirect_rate = 10;

///< Recent failed-redirect count at/above this fires failed_redirect_burst.
constexpr std::uint32_t k_failed_redirect_burst = 5;

///< Recent distinct-link count at/above this fires link_spike_detected.
constexpr std::uint32_t k_link_spike = 5;

///< Stored redirect volume at/above this fires high_activity_device.
constexpr std::uint64_t k_high_activity = 50;

}  // namespace

SuspicionAnalyzer::SuspicionAnalyzer(RiskThresholds thresholds)
    : m_scorer(thresholds)
{
}

SuspicionResult SuspicionAnalyzer::evaluate(
    const SuspicionContext& context) const
{
    const FingerprintSignals& signals = context.envelope.signals;
    std::vector<RiskReason> reasons;

    // --- Provider-signal rules (client-asserted) ---
    if (signals.bot) {
        reasons.push_back(RiskReason::bad_bot_detected);
    }
    if (signals.anti_detect_browser) {
        reasons.push_back(RiskReason::anti_detect_browser_detected);
    }
    if (signals.tampering) {
        if (signals.tampering_confidence > k_tampering_high_confidence) {
            reasons.push_back(RiskReason::browser_tampering_high_confidence);
        }
        else if (signals.tampering_confidence >= k_tampering_medium_confidence) {
            reasons.push_back(RiskReason::browser_tampering_medium_confidence);
        }
    }
    if (signals.anomaly_score > k_anomaly_high) {
        reasons.push_back(RiskReason::high_anomaly_score);
    }
    if (signals.virtual_machine) {
        reasons.push_back(RiskReason::virtual_machine_detected);
    }
    if (signals.vpn || signals.proxy || signals.tor || signals.relay
        || signals.datacenter)
    {
        reasons.push_back(RiskReason::vpn_proxy_tor_or_relay_detected);
    }
    if (context.ua_client_hint_mismatch) {
        reasons.push_back(RiskReason::ua_client_hint_inconsistency);
    }
    if (context.timezone_ip_geo_mismatch) {
        reasons.push_back(RiskReason::timezone_ip_geo_inconsistency);
    }

    // --- Local-consistency rules (server-observed from the stored graph) ---
    if (context.visitor_known_fingerprint_count >= k_many_fingerprints) {
        reasons.push_back(RiskReason::many_fingerprints_from_same_ip);
    }
    if (context.visitor_known_ip_count >= k_many_ips) {
        reasons.push_back(RiskReason::many_ips_for_same_fingerprint);
    }
    if (context.visitor_regeneration_attempt_count >= k_regeneration_burst) {
        reasons.push_back(RiskReason::fingerprint_regeneration_burst);
    }

    // --- URL-specific / velocity rules (server-observed recent window) ---
    if (context.recent_redirect_rate >= k_redirect_rate) {
        reasons.push_back(RiskReason::redirect_rate_too_high);
    }
    if (context.recent_failed_redirect_burst >= k_failed_redirect_burst) {
        reasons.push_back(RiskReason::failed_redirect_burst);
    }
    if (context.recent_link_spike >= k_link_spike) {
        reasons.push_back(RiskReason::link_spike_detected);
    }

    const std::uint64_t max_redirects =
        context.fingerprint_redirect_count > context.ip_redirect_count
            ? context.fingerprint_redirect_count
            : context.ip_redirect_count;
    const std::uint64_t device_activity =
        max_redirects > context.visitor_redirect_count
            ? max_redirects
            : context.visitor_redirect_count;
    if (device_activity >= k_high_activity) {
        reasons.push_back(RiskReason::high_activity_device);
    }

    SuspicionResult result;
    result.risk_score = m_scorer.total(reasons);
    result.risk_level = m_scorer.level(result.risk_score);
    result.risk_reasons = reasons;

    // --- Unverified-identity cap (D1 / T-204; close-review H2) ---
    // The cap is keyed on VERIFICATION, never the provider LABEL: any identity
    // that was not genuinely server-verified is unverified — `noop`, `thumbmark`,
    // AND a client-asserted `fingerprint_pro` (which carries
    // `pro_verified == false`). On unverified identity a `critical` level
    // requires at least one server-observed corroborating reason; otherwise cap
    // the LEVEL at high (the score is left unchanged). Only a genuinely verified
    // `fingerprint_pro` result (`pro_verified == true`, never this milestone) is
    // exempt — this closes the bypass where a forged `provider:"fingerprint_pro"`
    // POST reached `critical` from client signals alone.
    const bool verified =
        context.envelope.provider == FingerprintProvider::fingerprint_pro
        && context.envelope.pro_verified;
    if (!verified && result.risk_level == RiskLevel::critical) {
        bool has_server_observed = false;
        for (const RiskReason reason : reasons) {
            if (is_server_observed(reason)) {
                has_server_observed = true;
                break;
            }
        }
        if (!has_server_observed) {
            result.risk_level = RiskLevel::high;
        }
    }

    return result;
}

}  // namespace fingerprint
}  // namespace url_shortener
