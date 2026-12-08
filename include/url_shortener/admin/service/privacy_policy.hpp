#pragma once

#include <cstdint>
#include <string>

// Forward declaration: the privacy policy is built from the process-wide
// runtime configuration, but this header stays free of `core/config.hpp` so it
// can be included by the masking service and the identity handlers without
// dragging in the full config surface. The factory is defined in
// `privacy_policy.cpp`.
struct ServerConfig;

namespace url_shortener
{
namespace admin
{

/**
 * @brief Configurable, non-secret privacy inputs for @ref MaskingService and
 * the read-only Settings view (subtask 02, ruling D5).
 *
 * Sourced from @ref ServerConfig / CLI flags / environment (never a secret).
 * The policy carries **no** secret-bearing field — never the analytics HMAC
 * salt, the Fingerprint Pro API key, the admin CSRF key, a SOCI DSN, a TLS key
 * path, the admin data directory, or a bind address (threat model T-229,
 * standing requirement 11). Adding a secret-bearing field is forbidden: the
 * Settings view renders every field verbatim. The masking transforms are
 * role-independent and do not depend on any of these inputs; the inputs exist
 * so the one policy object feeds both the masking service and the Settings view
 * from a single source (ADR 0004 §10/§11; subtask 01 requirement 6).
 */
class PrivacyPolicy
{
public:
    /**
     * @brief The non-secret privacy inputs. Defaults match the shipped CLI
     * defaults so a default-constructed policy is safe for masking (the
     * transforms never consult these values).
     */
    struct Config
    {
        ///< Retention age in days for identity rows
        ///< (`--admin-identity-retention-days`, default 90). Rendered by the
        ///< Settings view; never used by masking.
        std::uint32_t identity_retention_days = 90;

        ///< Retention age in days for the audit trails
        ///< (`--admin-audit-retention-days`, default 365). Rendered by the
        ///< Settings view; never used by masking.
        std::uint32_t audit_retention_days = 365;

        ///< Fixed label describing the coarse-IP display granularity (IPv4
        ///< `/24`, IPv6 `/48`). A display string, not a tunable — the
        ///< coarsening happens at ingest and is uniform for every role (ADR
        ///< 0004 §11).
        std::string coarse_ip_granularity = "ipv4_24_ipv6_48";

        ///< Selected fingerprint provider label, one of `noop` / `thumbmark` /
        ///< `fingerprint_pro` (`--fingerprint-provider`, default `noop`). A
        ///< name, never the provider's API key. @ref makePrivacyPolicy
        ///< normalizes any value off that allowlist to `"unknown"` so the
        ///< Settings view (which renders this verbatim) never echoes a mis-set
        ///< config string.
        std::string fingerprint_provider = "noop";

        ///< Whether the public fingerprint-tracking endpoints are enabled
        ///< (`--fingerprint-tracking-enabled`, default `false`). A boolean
        ///< flag, security-load-bearing but not itself a secret.
        bool tracking_enabled = false;
    };

    /**
     * @brief Constructs a policy from the supplied non-secret config.
     * @param config The privacy inputs; copied into the policy (the policy owns
     * its config, so it is safe to outlive the caller's @p config).
     */
    explicit PrivacyPolicy(Config config);

    /**
     * @brief The non-secret config, read by @ref MaskingService, the Settings
     * view (subtask 02), and the retention jobs.
     * @return A const reference to the owned config; valid for the policy's
     * lifetime.
     */
    const Config& config() const noexcept;

private:
    ///< The owned, non-secret privacy inputs.
    Config m_config_;
};

/**
 * @brief Builds a @ref PrivacyPolicy from the process-wide runtime config,
 * projecting **only** the non-secret privacy inputs (threat model T-229).
 *
 * Maps `ServerConfig::admin.admin_identity_retention_days`,
 * `admin.admin_audit_retention_days`, `fingerprint.provider` and
 * `fingerprint.tracking_enabled` onto @ref PrivacyPolicy::Config; the coarse-IP
 * granularity is the fixed label. Negative retention day counts (the config
 * stores them as signed) are clamped to `0`, and `fingerprint.provider` is
 * normalized against the fixed allowlist `{noop, thumbmark, fingerprint_pro}`
 * (anything else becomes `"unknown"`) so a mis-set value is never echoed into
 * the Settings view. No secret is read. Provided for the composition root and
 * the subtask 02 Settings view so the one policy object is sourced from one
 * place.
 * @param config The process-wide runtime configuration.
 * @return A policy carrying the projected non-secret inputs.
 */
PrivacyPolicy makePrivacyPolicy(const ServerConfig& config);

}  // namespace admin
}  // namespace url_shortener
