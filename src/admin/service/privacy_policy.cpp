#include <array>
#include <string_view>
#include <utility>

#include "url_shortener/admin/service/privacy_policy.hpp"

#include "url_shortener/core/config.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

///< Allowlist of fingerprint provider labels the Settings view may render
///< verbatim, matching the `--fingerprint-provider` enum. Mirrors the
///< `normalize_backend` allowlist discipline in `src/app/system_info.cpp`
///< (threat model T-53/T-229): the raw config string is never echoed unless it
///< is one of these fixed names.
constexpr std::array<std::string_view, 3> k_fingerprint_providers = {
    "noop",
    "thumbmark",
    "fingerprint_pro",
};

///< Fixed placeholder for any provider string outside the allowlist, so a
///< mis-set `--fingerprint-provider` value is never reflected into the Settings
///< view (consistent with `k_unknown_backend` in `system_info.cpp`).
constexpr std::string_view k_unknown_provider = "unknown";

/**
 * @brief Normalizes the configured fingerprint provider against the fixed
 * allowlist.
 * @param value The raw configured provider string.
 * @return @p value when it exactly matches an allowed provider name; otherwise
 * @ref k_unknown_provider. The raw value is never returned when off the
 * allowlist (threat model T-53/T-229).
 */
std::string normalize_provider(const std::string& value)
{
    for (const std::string_view name : k_fingerprint_providers) {
        if (value == name) {
            return value;
        }
    }
    return std::string(k_unknown_provider);
}

}  // namespace

PrivacyPolicy::PrivacyPolicy(Config config)
    : m_config_(std::move(config))
{
}

const PrivacyPolicy::Config& PrivacyPolicy::config() const noexcept
{
    return m_config_;
}

PrivacyPolicy makePrivacyPolicy(const ServerConfig& config)
{
    PrivacyPolicy::Config out;
    // Retention day counts are stored signed in ServerConfig; clamp any
    // negative value to 0 before narrowing to the unsigned policy field (a
    // negative count means "disabled" to the jobs; the Settings view renders
    // 0).
    const std::int32_t identity_days =
        config.admin.admin_identity_retention_days;
    const std::int32_t audit_days = config.admin.admin_audit_retention_days;
    out.identity_retention_days =
        identity_days < 0 ? 0u : static_cast<std::uint32_t>(identity_days);
    out.audit_retention_days =
        audit_days < 0 ? 0u : static_cast<std::uint32_t>(audit_days);
    // Fixed display label (the coarsening is uniform at ingest, ADR 0004 §11).
    out.coarse_ip_granularity = "ipv4_24_ipv6_48";
    // Non-secret provider name and tracking flag only. The provider is
    // normalized against the fixed allowlist {noop, thumbmark, fingerprint_pro}
    // so a mis-set value is reported as "unknown" rather than echoed verbatim
    // into the Settings view (consistent with normalize_backend in
    // system_info.cpp; threat model T-53/T-229).
    out.fingerprint_provider = normalize_provider(config.fingerprint.provider);
    out.tracking_enabled = config.fingerprint.tracking_enabled;
    return PrivacyPolicy(std::move(out));
}

}  // namespace admin
}  // namespace url_shortener
