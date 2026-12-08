#define BOOST_TEST_MODULE admin_export_api_test
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"

// Test type: integration (the POST /admin/api/v1/exports/* job routes + GET
// /settings over a real admin runtime with the process JobRunner).
// Scenario: export.analytics (csv+json) and link.export succeed with a `j-` id
//   and an inline result; a `path` arg is refused (inline-only, D1/G4); an
//   over-cap request fails with an explicit error and no partial body (T-233/
//   T-225); GET /settings returns system.info incl. the privacy sub-object.
// Boundaries: csv vs json, path refusal, range over the 366-day cap, in-job
//   inline (1 MiB) cap, settings happy path.
// On failure first check: AdminCommandEndpoints::runJobRoute,
// export_commands.cpp
//   (factory range check + body caps), settingsObjectRoute wiring.

using namespace exporttest;

BOOST_AUTO_TEST_CASE(analytics_csv_export_succeeds_inline)
{
    ExportHarness h;
    const std::string slug = "exp80-csv";
    analyticsClickRepository().InsertBatch(
        {clickAt(1'700'000'100, slug, 301), clickAt(1'700'000'200, slug, 404)});

    const auto s =
        h.submit("/admin/api/v1/exports/analytics",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600,"
                 "\"bucket\":\"hour\",\"slug\":\""
                     + slug + "\"}",
                 ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 202);
    BOOST_REQUIRE(!s.id.empty());
    BOOST_TEST(s.id.rfind("j-", 0) == 0u);

    const auto res = h.poll(s.id, ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"state\":\"succeeded\"") != std::string::npos);
    BOOST_TEST(res.body().find("\"rows\":") != std::string::npos);
    // The inline CSV header is embedded in the result `data` string.
    BOOST_TEST(res.body().find("bucket_start,redirects") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(analytics_json_export_succeeds_inline)
{
    ExportHarness h;
    const std::string slug = "exp80-json";
    analyticsClickRepository().InsertBatch({clickAt(1'700'000'100, slug, 302)});

    const auto s =
        h.submit("/admin/api/v1/exports/analytics",
                 "{\"format\":\"json\",\"from\":1700000000,\"to\":1700003600,"
                 "\"slug\":\""
                     + slug + "\"}",
                 ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 202);
    const auto res = h.poll(s.id, ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"state\":\"succeeded\"") != std::string::npos);
    BOOST_TEST(res.body().find("\\\"bucket_start\\\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(url_pairs_export_succeeds)
{
    ExportHarness h;
    const auto s = h.submit("/admin/api/v1/exports/url-pairs",
                            "{\"format\":\"csv\"}",
                            ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 202);
    BOOST_TEST(s.id.rfind("j-", 0) == 0u);
}

BOOST_AUTO_TEST_CASE(path_argument_is_refused)
{
    ExportHarness h;
    const auto s = h.submit("/admin/api/v1/exports/analytics",
                            "{\"format\":\"csv\",\"path\":\"/tmp/export.csv\"}",
                            ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 400);
    BOOST_TEST(s.body.find("\"code\":\"invalid_request\"")
               != std::string::npos);
    // No job id handed out: nothing was submitted.
    BOOST_TEST(s.id.empty());
}

BOOST_AUTO_TEST_CASE(over_range_cap_is_rejected_at_submit_no_body)
{
    ExportHarness h;
    // A span over the pinned 366-day cap is rejected on the caller thread; no
    // job is created and no partial body is produced (T-233).
    const auto s = h.submit(
        "/admin/api/v1/exports/redirect-events",
        "{\"format\":\"csv\",\"from\":0,\"to\":40000000}",  // > 366 days
        ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 400);
    BOOST_TEST(s.body.find("\"code\":\"invalid_request\"")
               != std::string::npos);
    BOOST_TEST(s.body.find("\"data\"") == std::string::npos);
    BOOST_TEST(s.id.empty());
}

BOOST_AUTO_TEST_CASE(over_inline_cap_fails_in_job_with_no_partial_body)
{
    ExportHarness h;
    const std::string slug = "exp80-huge";
    // Enough masked rows that the inline JSON exceeds the 1 MiB cap; the job
    // fails with invalid_request and carries no `data` (T-233, no partial
    // body).
    std::vector<analytics::ClickEvent> events;
    events.reserve(12000);
    for (long long i = 0; i < 12000; ++i) {
        events.push_back(clickAt(1'700'000'000 + i,
                                 slug,
                                 301,
                                 "https://ref.example.com/landing-page"));
    }
    analyticsClickRepository().InsertBatch(events);

    const auto s = h.submit(
        "/admin/api/v1/exports/redirect-events",
        "{\"format\":\"json\",\"from\":1700000000,\"to\":1700100000,\"slug\":\""
            + slug + "\"}",
        ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status,
                        202);  // accepted; the cap trips while running
    const auto res = h.poll(s.id, ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"state\":\"failed\"") != std::string::npos);
    // The job record's error carries the invalid_field code (the HTTP envelope
    // maps it to invalid_request; the record uses the canonical code name).
    BOOST_TEST(res.body().find("\"code\":\"invalid_field\"")
               != std::string::npos);
    BOOST_TEST(res.body().find("result too large") != std::string::npos);
    // The failed record carries no result object (no partial export body).
    BOOST_TEST(res.body().find("\"result\":") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(settings_returns_system_info_with_privacy)
{
    ExportHarness h;
    const auto res = h.get("/admin/api/v1/settings",
                           ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"privacy\":{") != std::string::npos);
    BOOST_TEST(res.body().find("\"masking\":\"coarse\"") != std::string::npos);
}
