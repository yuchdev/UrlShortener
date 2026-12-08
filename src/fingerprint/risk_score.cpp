#include "url_shortener/fingerprint/risk_score.hpp"

namespace url_shortener
{
namespace fingerprint
{

std::string to_string(RiskLevel level)
{
    switch (level) {
        case RiskLevel::low:
            return "low";
        case RiskLevel::medium:
            return "medium";
        case RiskLevel::high:
            return "high";
        case RiskLevel::critical:
            return "critical";
    }
    return "low";
}

std::string to_string(RiskReason reason)
{
    switch (reason) {
        case RiskReason::bad_bot_detected:
            return "bad_bot_detected";
        case RiskReason::anti_detect_browser_detected:
            return "anti_detect_browser_detected";
        case RiskReason::browser_tampering_high_confidence:
            return "browser_tampering_high_confidence";
        case RiskReason::browser_tampering_medium_confidence:
            return "browser_tampering_medium_confidence";
        case RiskReason::high_anomaly_score:
            return "high_anomaly_score";
        case RiskReason::virtual_machine_detected:
            return "virtual_machine_detected";
        case RiskReason::vpn_proxy_tor_or_relay_detected:
            return "vpn_proxy_tor_or_relay_detected";
        case RiskReason::high_activity_device:
            return "high_activity_device";
        case RiskReason::many_fingerprints_from_same_ip:
            return "many_fingerprints_from_same_ip";
        case RiskReason::many_ips_for_same_fingerprint:
            return "many_ips_for_same_fingerprint";
        case RiskReason::fingerprint_regeneration_burst:
            return "fingerprint_regeneration_burst";
        case RiskReason::redirect_rate_too_high:
            return "redirect_rate_too_high";
        case RiskReason::failed_redirect_burst:
            return "failed_redirect_burst";
        case RiskReason::link_spike_detected:
            return "link_spike_detected";
        case RiskReason::ua_client_hint_inconsistency:
            return "ua_client_hint_inconsistency";
        case RiskReason::timezone_ip_geo_inconsistency:
            return "timezone_ip_geo_inconsistency";
    }
    return "";
}

bool is_server_observed(RiskReason reason)
{
    switch (reason) {
        case RiskReason::many_fingerprints_from_same_ip:
        case RiskReason::many_ips_for_same_fingerprint:
        case RiskReason::fingerprint_regeneration_burst:
        case RiskReason::redirect_rate_too_high:
        case RiskReason::failed_redirect_burst:
            return true;
        default:
            return false;
    }
}

RiskScore::RiskScore(RiskThresholds thresholds)
    : m_thresholds(thresholds)
{
}

std::uint32_t RiskScore::points_for(RiskReason reason)
{
    // Fixed point table (subtask 02 requirement 2). Values pinned by the draft
    // where given; the remainder are chosen conservative weights.
    // Client-asserted signals cannot author these values (T-205).
    switch (reason) {
        case RiskReason::bad_bot_detected:
            return 40;
        case RiskReason::anti_detect_browser_detected:
            return 40;
        case RiskReason::browser_tampering_high_confidence:
            return 35;
        case RiskReason::browser_tampering_medium_confidence:
            return 20;
        case RiskReason::high_anomaly_score:
            return 35;
        case RiskReason::virtual_machine_detected:
            return 20;
        case RiskReason::vpn_proxy_tor_or_relay_detected:
            return 20;
        case RiskReason::high_activity_device:
            return 15;
        case RiskReason::many_fingerprints_from_same_ip:
            return 20;
        case RiskReason::many_ips_for_same_fingerprint:
            return 20;
        case RiskReason::fingerprint_regeneration_burst:
            return 30;
        case RiskReason::redirect_rate_too_high:
            return 20;
        case RiskReason::failed_redirect_burst:
            return 15;
        case RiskReason::link_spike_detected:
            return 15;
        case RiskReason::ua_client_hint_inconsistency:
            return 10;
        case RiskReason::timezone_ip_geo_inconsistency:
            return 10;
    }
    return 0;
}

std::uint32_t RiskScore::total(const std::vector<RiskReason>& reasons) const
{
    std::uint32_t sum = 0;
    for (const RiskReason reason : reasons) {
        sum += points_for(reason);
    }
    if (sum > 100) {
        sum = 100;
    }
    return sum;
}

RiskLevel RiskScore::level(std::uint32_t score) const
{
    if (score >= m_thresholds.critical) {
        return RiskLevel::critical;
    }
    if (score >= m_thresholds.high) {
        return RiskLevel::high;
    }
    if (score >= m_thresholds.medium) {
        return RiskLevel::medium;
    }
    return RiskLevel::low;
}

const RiskThresholds& RiskScore::thresholds() const
{
    return m_thresholds;
}

}  // namespace fingerprint
}  // namespace url_shortener
