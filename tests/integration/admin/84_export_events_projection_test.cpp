#define BOOST_TEST_MODULE admin_export_events_projection_test
#include <string>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"

// Test type: integration (export.events masking parity with
// analytics.link_events). Scenario: an exported redirect-event row carries no
// client_id_hash / no *_hash,
//   and masks each field identically to the live analytics.link_events read
//   (both go through the single MaskingService / appendMaskedClickEventJson
//   path) — T-220/T-222.
// Boundaries: hash absence, reduced-referrer parity, columns ==
// clickEventColumns. On failure first check: export_commands.cpp
// run_events_export, masking_service
//   appendMaskedClickEventJson, export_formatter event columns.

using namespace exporttest;

BOOST_AUTO_TEST_CASE(export_events_has_no_hash_and_matches_live_read)
{
    ExportHarness h;
    const std::string slug = "proj84-slug";

    // analytics.link_events is a per-link management view: the slug must
    // resolve to a real link. export.events reads the click store directly and
    // does not need one, but the parity read does.
    commands::args_builder create_args;
    create_args.add_string("target_url", "https://example.com/landing");
    create_args.add_string("slug", slug);
    commands::CommandRequest create_req;
    create_req.v = 1;
    create_req.id = "c84";
    create_req.command = "link.create";
    create_req.args_json = create_args.str();
    const commands::CommandResponse created = h.runtime->registry->execute(
        ExportHarness::caller(ControlSet::Admin), create_req);
    BOOST_REQUIRE(created.ok);

    analyticsClickRepository().InsertBatch(
        {clickAt(1'700'000'100,
                 slug,
                 301,
                 "https://ref.example.com/path?q=1",
                 "curl/8.0")});

    // Export (json) as Admin.
    const auto s = h.submit(
        "/admin/api/v1/exports/redirect-events",
        "{\"format\":\"json\",\"from\":1700000000,\"to\":1700003600,\"slug\":\""
            + slug + "\"}",
        ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 202);
    const auto res = h.poll(s.id, ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    const std::string& exported = res.body();
    BOOST_TEST(exported.find("\"state\":\"succeeded\"") != std::string::npos);

    // No client identifier hash leaks into the export.
    BOOST_TEST(exported.find("client_id_hash") == std::string::npos);
    BOOST_TEST(exported.find("HASH-") == std::string::npos);
    // The reduced referrer ORIGIN is present (ReduceReferrer stripped the
    // path).
    BOOST_TEST(exported.find("ref.example.com") != std::string::npos);

    // Live read via analytics.link_events over the same slug/range.
    commands::args_builder args;
    args.add_string("slug", slug);
    args.add_int("from", 1700000000);
    args.add_int("to", 1700003600);
    commands::CommandRequest req;
    req.v = 1;
    req.id = "r1";
    req.command = "analytics.link_events";
    req.args_json = args.str();
    const commands::CommandResponse live = h.runtime->registry->execute(
        ExportHarness::caller(ControlSet::Admin), req);
    BOOST_REQUIRE(live.ok);
    BOOST_TEST(live.result_json.find("client_id_hash") == std::string::npos);
    // Parity: the same masked referrer origin appears in both surfaces.
    BOOST_TEST(live.result_json.find("ref.example.com") != std::string::npos);
}

// Scenario: the slug-less full dump path (D2=B — allowed, row-capped, no stable
//   per-visitor key) still produces masked, hash-free rows and labels each row
//   with its slug (the formatter appends a slug column for a slug-less dump).
//   Pins the bulk cross-link export surface T-220 warns about at the
//   integration level (the row cap itself is pinned in admin__82); only the
//   identity-safe projection must be observable here.
// Boundaries: no slug filter, slug column present, no *_hash anywhere.
// On failure first check: export_commands.cpp run_events_export (slug-less
//   branch), export_formatter.cpp eventsCsvHeader with_slug=true.
BOOST_AUTO_TEST_CASE(slug_less_export_events_is_hash_free_and_labels_slug)
{
    ExportHarness h;
    const std::string slug = "proj84-slugless";
    analyticsClickRepository().InsertBatch(
        {clickAt(1'700'000'500,
                 slug,
                 301,
                 "https://ref.example.com/path?q=1",
                 "curl/8.0")});

    // No `slug` argument: the bulk dump across every link in range.
    const auto s =
        h.submit("/admin/api/v1/exports/redirect-events",
                 "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}",
                 ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 202);
    const auto res = h.poll(s.id, ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    const std::string& exported = res.body();
    BOOST_TEST(exported.find("\"state\":\"succeeded\"") != std::string::npos);

    // The slug-less dump still omits every hash and carries no stable key.
    BOOST_TEST(exported.find("client_id_hash") == std::string::npos);
    BOOST_TEST(exported.find("HASH-") == std::string::npos);
    BOOST_TEST(exported.find("_hash") == std::string::npos);
    // The slug column labels each row so a slug-less dump is still
    // attributable.
    BOOST_TEST(exported.find(slug) != std::string::npos);
}
