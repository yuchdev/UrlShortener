#define BOOST_TEST_MODULE admin_settings_secret_scan_test
#include <string>

#include <boost/test/unit_test.hpp>
#include <url_shortener/app/system_info.hpp>
#include <url_shortener/config/storage_config.hpp>
#include <url_shortener/core/config.hpp>

#include "export_test_support.hpp"

// Test type: integration (GET /admin/api/v1/settings secret denylist,
// D5/T-229). Scenario: the Settings view publishes the allowlisted non-secret
// privacy facts
//   (retention days, coarse-IP label, fingerprint provider NAME, tracking flag,
//   fixed masking label) and NONE of the named secrets (analytics salt,
//   Fingerprint Pro API key, CSRF key, DSN, TLS key path, admin-data-dir, bind
//   address) even when every one of those fields is set to a distinctive value.
// Boundaries: non-default provider/tracking/retention surfaced; every secret
//   sentinel absent.
// On failure first check: app::make_system_info allowlist,
// serializeSystemInfoJson
//   privacy block, admin::makePrivacyPolicy.

using namespace exporttest;

namespace
{

// A unique, obviously-fake marker every secret sentinel shares; built at
// runtime (never a literal credential) so the settings body can be scanned for
// it.
const std::string k_marker = std::string("SENT1NEL_") + "08x02";

void publishSnapshotWithSecrets()
{
    ServerConfig cfg;
    // Distinctive fake sentinels in every secret-bearing field, assembled at
    // runtime so no credential literal is embedded in the source.
    cfg.analytics_client_hash_salt = std::string("salt_") + k_marker;
    cfg.fingerprint.pro_api_key = std::string("apikey_") + k_marker;
    cfg.admin.csrf_key = std::string("csrf_") + k_marker;
    cfg.admin.data_dir = std::string("datadir_") + k_marker;
    cfg.admin.bind_address = "10.9.8.7";  // distinctive non-loopback literal
    cfg.tls.private_key_file = std::string("tlskey_") + k_marker;
    cfg.http_bind_address = "10.9.8.6";
    // Non-default, non-secret privacy inputs that MUST surface.
    cfg.fingerprint.provider = "thumbmark";
    cfg.fingerprint.tracking_enabled = true;
    cfg.admin.admin_identity_retention_days = 42;
    cfg.admin.admin_audit_retention_days = 99;

    app::set_process_system_info(app::make_system_info(StorageConfig {}, cfg));
}

}  // namespace

BOOST_AUTO_TEST_CASE(settings_surfaces_privacy_facts_and_leaks_no_secret)
{
    publishSnapshotWithSecrets();
    ExportHarness h;
    const auto res = h.get("/admin/api/v1/settings",
                           ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    const std::string& body = res.body();

    // Allowlisted privacy facts present, reflecting the config.
    BOOST_TEST(body.find("\"privacy\":{") != std::string::npos);
    BOOST_TEST(body.find("\"identity_retention_days\":42")
               != std::string::npos);
    BOOST_TEST(body.find("\"audit_retention_days\":99") != std::string::npos);
    BOOST_TEST(body.find("\"coarse_ip_granularity\":\"ipv4_24_ipv6_48\"")
               != std::string::npos);
    BOOST_TEST(body.find("\"fingerprint_provider\":\"thumbmark\"")
               != std::string::npos);
    BOOST_TEST(body.find("\"tracking_enabled\":true") != std::string::npos);
    BOOST_TEST(body.find("\"masking\":\"coarse\"") != std::string::npos);

    // No named secret leaks: neither the shared marker nor the bind addresses.
    BOOST_TEST(body.find(k_marker) == std::string::npos);
    BOOST_TEST(body.find("10.9.8.7") == std::string::npos);
    BOOST_TEST(body.find("10.9.8.6") == std::string::npos);
}
