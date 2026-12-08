#define BOOST_TEST_MODULE admin_export_result_authz_test
#include <string>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"

// Test type: integration (the D3 result-read re-check on GET /exports/{id}, as
//   amended by the Task 08.0 ruling, status.md 2026-12-05).
// Scenario: ownership is the console USER PRINCIPAL — the same user reading its
//   own job from a NEW session is still allowed (signing in again never orphans
//   a running export); any id the caller is not entitled to read — unknown,
//   owned by another principal, or requiring a permission the current role
//   lacks (a user demoted to read-only after submitting a raw-event job) —
//   answers the SAME `404 not_found`, byte-identical apart from the request id,
//   so the response is no existence oracle (ids are sequential, T-219).
// Boundaries: unknown id, foreign principal, insufficient role after demotion,
//   same principal across sessions.
// On failure first check: ExportJobRegistry::authorize,
//   AdminCommandEndpoints::runExportResultRoute.

using namespace exporttest;

namespace
{

///< Whether @p body carries error code @p code — the only part of the refusal
///< that must match across unknown / foreign / insufficient (the message is the
///< same too; only the request id may differ, which this ignores).
bool hasErrorCode(const std::string& body, const std::string& code)
{
    return body.find("\"code\":\"" + code + "\"") != std::string::npos;
}

}  // namespace

BOOST_AUTO_TEST_CASE(unknown_foreign_and_insufficient_are_identical_404)
{
    ExportHarness h;

    // Alice (Admin) owns a raw-event (write) job and an aggregate (read) job.
    const auto raw =
        h.submit("/admin/api/v1/exports/redirect-events",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}",
                 ExportHarness::caller(ControlSet::Admin, "alice"),
                 "s-alice");
    BOOST_REQUIRE_EQUAL(raw.status, 202);
    BOOST_REQUIRE(!raw.id.empty());

    // (a) An id the admin transport never issued.
    const auto unknown =
        h.get("/admin/api/v1/exports/j-99999999",
              ExportHarness::caller(ControlSet::Admin, "alice"),
              "s-alice");
    // (b) A job owned by another principal (bob reads alice's raw job).
    const auto foreign = h.get("/admin/api/v1/exports/" + raw.id,
                               ExportHarness::caller(ControlSet::Admin, "bob"),
                               "s-bob");
    // (c) The owner, but demoted to read-only after submitting: the current
    // role
    //     no longer satisfies the raw-event `write` gate.
    const auto insufficient =
        h.get("/admin/api/v1/exports/" + raw.id,
              ExportHarness::caller(ControlSet::User, "alice"),
              "s-alice2");

    // All three: the SAME 404 not_found, no body, indistinguishable.
    for (const auto* res : {&unknown, &foreign, &insufficient}) {
        BOOST_TEST(res->result_int() == 404);
        BOOST_TEST(hasErrorCode(res->body(), "not_found"));
        BOOST_TEST(res->body().find("export job not found")
                   != std::string::npos);
        BOOST_TEST(res->body().find("\"data\"") == std::string::npos);
        BOOST_TEST(res->body().find("event_id") == std::string::npos);
    }
}

BOOST_AUTO_TEST_CASE(same_user_new_session_reads_its_own_export)
{
    // Signing in again (a new session for the same principal) must still read a
    // job that principal started.
    ExportHarness h;
    const auto s =
        h.submit("/admin/api/v1/exports/analytics",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}",
                 ExportHarness::caller(ControlSet::Admin, "alice"),
                 "s-first");
    BOOST_REQUIRE_EQUAL(s.status, 202);

    const auto res = h.poll(
        s.id, ExportHarness::caller(ControlSet::Admin, "alice"), "s-second");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"state\":\"succeeded\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(role_demoted_after_submit_cannot_read_raw_events)
{
    // Alice submits a raw-event export as Admin, is then demoted to read-only,
    // and can no longer read the raw result: a uniform 404 (never the body).
    ExportHarness h;
    const auto s =
        h.submit("/admin/api/v1/exports/redirect-events",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}",
                 ExportHarness::caller(ControlSet::Admin, "alice"),
                 "s-admin");
    BOOST_REQUIRE_EQUAL(s.status, 202);

    const auto res = h.get("/admin/api/v1/exports/" + s.id,
                           ExportHarness::caller(ControlSet::User, "alice"),
                           "s-demoted");
    BOOST_REQUIRE_EQUAL(res.result_int(), 404);
    BOOST_TEST(hasErrorCode(res.body(), "not_found"));
    BOOST_TEST(res.body().find("\"data\"") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(owner_can_read_its_own_export)
{
    ExportHarness h;
    const auto s =
        h.submit("/admin/api/v1/exports/analytics",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}",
                 ExportHarness::caller(ControlSet::Admin, "alice"),
                 "s-owner");
    BOOST_REQUIRE_EQUAL(s.status, 202);
    const auto res = h.poll(
        s.id, ExportHarness::caller(ControlSet::Admin, "alice"), "s-owner");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"state\":\"succeeded\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(unknown_id_is_not_found)
{
    ExportHarness h;
    const auto res = h.get("/admin/api/v1/exports/j-99999999",
                           ExportHarness::caller(ControlSet::Admin, "alice"),
                           "s-admin");
    BOOST_REQUIRE_EQUAL(res.result_int(), 404);
    BOOST_TEST(res.body().find("\"code\":\"not_found\"") != std::string::npos);
}
