#define BOOST_TEST_MODULE admin_export_store_contention_test
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"

// Test type: integration (concurrency correctness of the paged export vs.
//   concurrent admin audit appends, over the IN-MEMORY stores).
//
// IMPORTANT — what this does and does NOT prove: the ExportHarness wires an
//   in-memory click repository (analyticsClickRepository()) and an in-memory
//   admin audit repository (InMemoryAdminAuditRepository). So this exercises
//   the two in-process mutexes (the click store's and the audit repo's) under
//   concurrency — it proves the paged export does not deadlock, lose, or
//   corrupt rows while the audit trail is written concurrently, and that the
//   export still completes with its full result. It does NOT exercise real
//   SQLite write-lock contention / busy_timeout between export paging and audit
//   writes: neither store is SQLite-backed here, and the export never touches
//   admin_auth.db at all (ruling 9, Task 08.0 close review). The real
//   SQLite-lock containment property is covered by admin__30
//   (30_admin_db_lock_contained_test) against a file-backed SQLite admin store.
// Scenario: a large export.events job (paged in bounded batches on a worker
//   thread) runs while the main thread keeps appending admin audit rows; every
//   concurrent audit append succeeds and the export still completes.
// Boundaries: concurrent writes to the in-memory admin audit trail during a
//   paged in-memory export; export completes with a non-empty result.
// On failure first check: export_commands.cpp paging (k_events_page_size),
//   PersistentAuditSink / InMemoryAdminAuditRepository locking.

using namespace exporttest;

BOOST_AUTO_TEST_CASE(
    large_export_and_concurrent_audit_writes_on_inmemory_stores_do_not_corrupt)
{
    ExportHarness h;
    const std::string slug = "cont85-slug";
    std::vector<analytics::ClickEvent> events;
    events.reserve(3000);
    for (long long i = 0; i < 3000; ++i) {
        events.push_back(clickAt(1'700'000'000 + i, slug, 301));
    }
    analyticsClickRepository().InsertBatch(events);

    const auto s = h.submit(
        "/admin/api/v1/exports/redirect-events",
        "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700100000,\"slug\":\""
            + slug + "\"}",
        ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(s.status, 202);

    // While the export pages the store on a worker thread, keep writing to the
    // shared admin audit trail from this thread.
    const int pings = 50;
    for (int i = 0; i < pings; ++i) {
        storage::AdminAuditRecord row;
        row.occurred_at = 1'700'000'000 + i;
        row.console_user = "op";
        row.transport = "admin";
        row.action = "concurrent.ping";
        row.result = "ok";
        h.sink->recordTransportEvent(row);
    }
    BOOST_TEST(h.adminAuditCount("concurrent.ping")
               == static_cast<std::size_t>(pings));

    const auto res = h.poll(s.id, ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"state\":\"succeeded\"") != std::string::npos);
    // The export produced its full set of rows (3000) despite the contention.
    BOOST_TEST(res.body().find("\"rows\":3000") != std::string::npos);
}
