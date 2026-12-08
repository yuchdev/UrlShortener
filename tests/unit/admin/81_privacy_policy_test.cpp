#define BOOST_TEST_MODULE admin_privacy_policy
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/service/privacy_policy.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (PrivacyPolicy value type + the ServerConfig projection).
// Scenario: the policy owns a copy of its non-secret config; makePrivacyPolicy
//   maps the admin retention days + fingerprint provider/tracking flag off
//   ServerConfig, pins the fixed coarse-IP granularity label, clamps a negative
//   retention to 0, and carries no secret-bearing field (T-229, ADR 0004 §10).
// Boundaries: default config, negative retention clamp, non-noop provider, a
//   provider value off the {noop,thumbmark,fingerprint_pro} allowlist.
// On failure first check: privacy_policy.cpp (Config mapping / clamping /
//   normalize_provider allowlist).

using url_shortener::admin::makePrivacyPolicy;
using url_shortener::admin::PrivacyPolicy;

BOOST_AUTO_TEST_CASE(default_config_has_safe_non_secret_defaults)
{
    const PrivacyPolicy policy {PrivacyPolicy::Config {}};
    const PrivacyPolicy::Config& c = policy.config();
    BOOST_TEST(c.identity_retention_days == 90u);
    BOOST_TEST(c.audit_retention_days == 365u);
    BOOST_TEST(c.coarse_ip_granularity == "ipv4_24_ipv6_48");
    BOOST_TEST(c.fingerprint_provider == "noop");
    BOOST_TEST(c.tracking_enabled == false);
}

BOOST_AUTO_TEST_CASE(config_is_owned_by_value)
{
    PrivacyPolicy::Config input;
    input.identity_retention_days = 7;
    input.fingerprint_provider = "thumbmark";
    const PrivacyPolicy policy {input};
    // Mutating the source after construction does not affect the owned copy.
    input.identity_retention_days = 999;
    input.fingerprint_provider = "fingerprint_pro";
    BOOST_TEST(policy.config().identity_retention_days == 7u);
    BOOST_TEST(policy.config().fingerprint_provider == "thumbmark");
}

BOOST_AUTO_TEST_CASE(make_privacy_policy_maps_non_secret_server_config)
{
    ServerConfig cfg;
    cfg.admin.admin_identity_retention_days = 30;
    cfg.admin.admin_audit_retention_days = 180;
    cfg.fingerprint.provider = "fingerprint_pro";
    cfg.fingerprint.tracking_enabled = true;

    const PrivacyPolicy policy = makePrivacyPolicy(cfg);
    const PrivacyPolicy::Config& c = policy.config();
    BOOST_TEST(c.identity_retention_days == 30u);
    BOOST_TEST(c.audit_retention_days == 180u);
    BOOST_TEST(c.coarse_ip_granularity == "ipv4_24_ipv6_48");
    BOOST_TEST(c.fingerprint_provider == "fingerprint_pro");
    BOOST_TEST(c.tracking_enabled == true);
}

BOOST_AUTO_TEST_CASE(make_privacy_policy_normalizes_allowlisted_providers)
{
    // Each allowlisted provider name is passed through verbatim.
    for (const char* name : {"noop", "thumbmark", "fingerprint_pro"}) {
        ServerConfig cfg;
        cfg.fingerprint.provider = name;
        const PrivacyPolicy policy = makePrivacyPolicy(cfg);
        BOOST_TEST(policy.config().fingerprint_provider == std::string(name));
    }
}

BOOST_AUTO_TEST_CASE(make_privacy_policy_maps_offlist_provider_to_unknown)
{
    // A provider value outside the allowlist (e.g. a mis-set config string) is
    // reported as the fixed "unknown" label, never echoed verbatim into the
    // Settings view (consistent with normalize_backend in system_info.cpp).
    ServerConfig cfg;
    cfg.fingerprint.provider = "some-unexpected-value";
    const PrivacyPolicy policy = makePrivacyPolicy(cfg);
    BOOST_TEST(policy.config().fingerprint_provider == "unknown");
}

BOOST_AUTO_TEST_CASE(make_privacy_policy_clamps_negative_retention_to_zero)
{
    ServerConfig cfg;
    cfg.admin.admin_identity_retention_days = -1;
    cfg.admin.admin_audit_retention_days = -365;

    const PrivacyPolicy policy = makePrivacyPolicy(cfg);
    BOOST_TEST(policy.config().identity_retention_days == 0u);
    BOOST_TEST(policy.config().audit_retention_days == 0u);
}
