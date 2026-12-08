#define BOOST_TEST_MODULE admin_readonly_cannot_export_raw_events_test
#include <string>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"

// Test type: integration (the raw-event export permission raise on create).
// Scenario: a read-only (User) session cannot CREATE an export.events export
//   regardless of anything else (the command's permission_for raises to write,
//   so the registry refuses `not_authorized`); the same session CAN create an
//   export.analytics export (read). The read-side denial is in
//   83_export_result_authz_test (D3).
// Boundaries: User vs Admin role on export.events; User on export.analytics.
// On failure first check: ExportPolicy::eventsPermissionFor, the registry
//   permission raise, AdminCommandEndpoints::runJobRoute error mapping.

using namespace exporttest;

BOOST_AUTO_TEST_CASE(readonly_user_cannot_create_raw_event_export)
{
    ExportHarness h;
    const auto s =
        h.submit("/admin/api/v1/exports/redirect-events",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}",
                 ExportHarness::caller(ControlSet::User));
    BOOST_REQUIRE_EQUAL(s.status, 403);
    BOOST_TEST(s.body.find("\"code\":\"not_authorized\"") != std::string::npos);
    BOOST_TEST(s.id.empty());
}

BOOST_AUTO_TEST_CASE(admin_can_create_raw_event_export)
{
    ExportHarness h;
    const auto s =
        h.submit("/admin/api/v1/exports/redirect-events",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}",
                 ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 202);
    BOOST_TEST(!s.id.empty());
}

BOOST_AUTO_TEST_CASE(readonly_user_can_create_analytics_export)
{
    ExportHarness h;
    const auto s =
        h.submit("/admin/api/v1/exports/analytics",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}",
                 ExportHarness::caller(ControlSet::User));
    BOOST_REQUIRE_EQUAL(s.status, 202);
    BOOST_TEST(!s.id.empty());
}
