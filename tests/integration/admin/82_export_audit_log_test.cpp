#define BOOST_TEST_MODULE admin_export_audit_log_test
#include <atomic>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"
#include "url_shortener/storage/i_admin_audit_repository.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: integration (export audit completeness + values-free content, D4,
//   as amended by the Task 08.0 ruling, status.md 2026-12-05).
// Scenario: ALL THREE export kinds (export.analytics, the reused link.export
// via
//   /exports/url-pairs, export.events) produce a request row AND a completion
//   row that share one job id; a failing job produces a failure row; the
//   GET /exports/{id} retrieval row carries the job id; every row is
//   values-free (argument NAMES only, never a value or secret) — the submitted
//   slug VALUE never appears in any row. Completion/failure rows are written
//   admin-side (so the reused link.export is audited without touching the
//   shared command, and every row carries target_id = the job id).
// Boundaries: request + completion sharing one id across three kinds, failure
//   (over-cap) row, retrieval id, values-free content; a transient audit-append
//   failure at the first terminal read (close-review L1) is fail-closed (503,
//   no body) and the next read writes exactly one completion row.
// On failure first check: runJobRoute submit-audit block (target_id),
//   AdminCommandEndpoints::writeTerminalExportAudit (completion/failure id,
//   latch begin/settle), runExportResultRoute retrieval audit (id),
//   ExportJobRegistry three-state latch.

using namespace exporttest;

namespace
{

///< Returns true for the terminal completion/failure audit actions
///< (`<command>.completed` / `<command>.failed`), the rows the L1 latch guards.
bool isTerminalAuditAction(const std::string& action)
{
    const auto ends_with = [&](const char* suffix)
    {
        const std::string s(suffix);
        return action.size() >= s.size()
            && action.compare(action.size() - s.size(), s.size(), s) == 0;
    };
    return ends_with(".completed") || ends_with(".failed");
}

/**
 * @brief An @ref storage::IAdminAuditRepository that fails the first N terminal
 * completion/failure appends (simulating a transient `SQLITE_BUSY`), delegating
 * every other append and all queries/deletes to a real in-memory trail.
 *
 * Used to exercise the close-review L1 fail-closed path: the first terminal
 * read must answer 503 with no body and write no completion row, and the next
 * read must re-write and settle exactly one row.
 */
class FailFirstTerminalAuditRepository final
    : public storage::IAdminAuditRepository
{
public:
    /**
     * @brief Constructs the fake with a budget of terminal appends to fail.
     * @param fail_budget How many terminal (`.completed`/`.failed`) appends to
     * reject before letting them through (default 1).
     */
    explicit FailFirstTerminalAuditRepository(int fail_budget = 1)
        : fail_budget_(fail_budget)
    {
    }

    bool append(const storage::AdminAuditRecord& record,
                std::string* error) override
    {
        if (isTerminalAuditAction(record.action)) {
            int expected = fail_budget_.load();
            while (expected > 0) {
                if (fail_budget_.compare_exchange_weak(expected, expected - 1))
                {
                    if (error != nullptr) {
                        *error = "injected transient audit failure";
                    }
                    return false;
                }
            }
        }
        return inner_.append(record, error);
    }

    bool query(const storage::AdminAuditQuery& query,
               storage::AdminAuditPage* out,
               std::string* error) override
    {
        return inner_.query(query, out, error);
    }

    bool deleteOlderThan(std::int64_t cutoff_epoch_s,
                         std::size_t max_rows,
                         std::size_t* deleted,
                         std::string* error) override
    {
        return inner_.deleteOlderThan(cutoff_epoch_s, max_rows, deleted, error);
    }

private:
    ///< Remaining terminal appends to fail before delegating.
    std::atomic<int> fail_budget_;

    ///< The real trail every non-failed append/query/delete delegates to.
    storage::inmemory::InMemoryAdminAuditRepository inner_;
};

///< One audit row projected to the fields these assertions read.
struct AuditRow
{
    std::string target_id;
    std::string result;
    std::string metadata;
};

///< All audit rows with @p action, newest-first, projected to @ref AuditRow.
std::vector<AuditRow> rowsFor(ExportHarness& h, const std::string& action)
{
    storage::AdminAuditQuery q;
    q.action = action;
    storage::AdminAuditPage page;
    std::string error;
    h.adminAudit.query(q, &page, &error);
    std::vector<AuditRow> out;
    for (const storage::AdminAuditRecord& row : page.items) {
        out.push_back({row.target_id,
                       row.result,
                       row.metadata_json.value_or(std::string())});
    }
    return out;
}

///< The single request+completion+retrieval id assertion shared by each kind.
void assertKindAudited(ExportHarness& h,
                       const std::string& command,
                       const std::string& job_id)
{
    const std::vector<AuditRow> request = rowsFor(h, command);
    const std::vector<AuditRow> completed = rowsFor(h, command + ".completed");
    bool request_has_id = false;
    for (const AuditRow& r : request) {
        request_has_id = request_has_id || r.target_id == job_id;
    }
    bool completed_has_id = false;
    for (const AuditRow& r : completed) {
        if (r.target_id == job_id) {
            completed_has_id = true;
            BOOST_TEST(r.result == "ok");
        }
    }
    BOOST_TEST(request_has_id);
    BOOST_TEST(completed_has_id);
}

}  // namespace

BOOST_AUTO_TEST_CASE(
    all_three_kinds_share_one_job_id_across_request_and_completion)
{
    ExportHarness h;
    const std::string slug = "aud82-marker-slug";
    analyticsClickRepository().InsertBatch({clickAt(1'700'000'100, slug, 301)});

    // export.analytics (read). A distinct session per kind so the per-session,
    // per-window-deduplicated retrieval row is not folded across kinds.
    const auto a = h.submit(
        "/admin/api/v1/exports/analytics",
        "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600,\"slug\":\""
            + slug + "\"}",
        ExportHarness::caller(ControlSet::Admin),
        "s-analytics");
    BOOST_REQUIRE_EQUAL(a.status, 202);
    BOOST_REQUIRE_EQUAL(
        h.poll(a.id, ExportHarness::caller(ControlSet::Admin), "s-analytics")
            .result_int(),
        200);

    // link.export via /exports/url-pairs (reused command, audited admin-side).
    const auto u = h.submit("/admin/api/v1/exports/url-pairs",
                            "{\"format\":\"csv\"}",
                            ExportHarness::caller(ControlSet::Admin),
                            "s-url");
    BOOST_REQUIRE_EQUAL(u.status, 202);
    BOOST_REQUIRE_EQUAL(
        h.poll(u.id, ExportHarness::caller(ControlSet::Admin), "s-url")
            .result_int(),
        200);

    // export.events (Admin-only, write-gated).
    const auto e = h.submit(
        "/admin/api/v1/exports/redirect-events",
        "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600,\"slug\":\""
            + slug + "\"}",
        ExportHarness::caller(ControlSet::Admin),
        "s-events");
    BOOST_REQUIRE_EQUAL(e.status, 202);
    BOOST_REQUIRE_EQUAL(
        h.poll(e.id, ExportHarness::caller(ControlSet::Admin), "s-events")
            .result_int(),
        200);

    assertKindAudited(h, "export.analytics", a.id);
    assertKindAudited(h, "link.export", u.id);
    assertKindAudited(h, "export.events", e.id);

    // Each kind's retrieval row carries its own job id (distinct sessions above
    // keep them from deduplicating into one row).
    const std::vector<AuditRow> reads = rowsFor(h, "export.result.read");
    for (const std::string& id : {a.id, u.id, e.id}) {
        bool found = false;
        for (const AuditRow& r : reads) {
            found = found || (r.target_id == id && r.result == "ok");
        }
        BOOST_TEST(found);
    }

    // Values-free: the submitted slug VALUE must never appear in any audit row
    // (only the argument NAME "slug" may, inside a submit row's `fields`).
    storage::AdminAuditQuery all;
    storage::AdminAuditPage page;
    std::string error;
    h.adminAudit.query(all, &page, &error);
    for (const storage::AdminAuditRecord& row : page.items) {
        if (row.metadata_json.has_value()) {
            BOOST_TEST(row.metadata_json->find(slug) == std::string::npos);
        }
        BOOST_TEST(row.target_id.find(slug) == std::string::npos);
    }
}

BOOST_AUTO_TEST_CASE(failed_export_writes_a_failure_row_with_the_job_id)
{
    ExportHarness h;
    const std::string slug = "aud82-fail-slug";
    // Over the 1 MiB inline cap -> the job fails and writes a .failed row.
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
    BOOST_REQUIRE_EQUAL(s.status, 202);
    const auto res = h.poll(s.id, ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"state\":\"failed\"") != std::string::npos);

    const std::vector<AuditRow> failed = rowsFor(h, "export.events.failed");
    bool found = false;
    for (const AuditRow& r : failed) {
        if (r.target_id == s.id) {
            found = true;
            // The failure row carries the canonical error-code name, no value.
            BOOST_TEST(r.result == "invalid_field");
            BOOST_TEST(r.metadata.find(slug) == std::string::npos);
        }
    }
    BOOST_TEST(found);
}

BOOST_AUTO_TEST_CASE(
    transient_audit_failure_at_first_read_is_fail_closed_then_recovers)
{
    // Close-review L1: the completion row is latched only after a SUCCESSFUL
    // append. A transient append failure at the first terminal read must answer
    // 503 with NO body (the result must not leave the server while its
    // completion row is missing); the owner's retry re-writes the row and
    // returns the body, and exactly one completion row exists.
    FailFirstTerminalAuditRepository fake(/*fail_budget=*/1);
    ExportHarness h(/*wire_audit=*/true, /*configure=*/ {}, &fake);

    const std::string slug = "aud82-l1-slug";
    analyticsClickRepository().InsertBatch({clickAt(1'700'000'100, slug, 301)});

    const auto sub = h.submit(
        "/admin/api/v1/exports/analytics",
        "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600,\"slug\":\""
            + slug + "\"}",
        ExportHarness::caller(ControlSet::Admin),
        "s-l1");
    BOOST_REQUIRE_EQUAL(sub.status, 202);

    // poll() returns as soon as it sees a non-200 answer; once the job is
    // terminal the first terminal read fails the audit append and returns 503.
    const auto first =
        h.poll(sub.id, ExportHarness::caller(ControlSet::Admin), "s-l1");
    BOOST_TEST(first.result_int() == 503);
    // Fail-closed: no result body leaked (no inline export payload).
    BOOST_TEST(first.body().find("\"data\":") == std::string::npos);
    BOOST_TEST(first.body().find("\"rows\":") == std::string::npos);

    // The failed append wrote no completion row.
    const auto completedRows = [&]()
    {
        storage::AdminAuditQuery q;
        q.action = "export.analytics.completed";
        storage::AdminAuditPage page;
        std::string error;
        fake.query(q, &page, &error);
        std::size_t with_id = 0;
        for (const storage::AdminAuditRecord& r : page.items) {
            if (r.target_id == sub.id) {
                ++with_id;
            }
        }
        return with_id;
    };
    BOOST_TEST(completedRows() == 0u);

    // The owner's retry now appends the completion row and returns the body.
    const auto second = h.get("/admin/api/v1/exports/" + sub.id,
                              ExportHarness::caller(ControlSet::Admin),
                              "s-l1");
    BOOST_REQUIRE_EQUAL(second.result_int(), 200);
    BOOST_TEST(second.body().find("\"state\":\"succeeded\"")
               != std::string::npos);

    // Exactly one completion row for this job id after recovery.
    BOOST_TEST(completedRows() == 1u);

    // A third read must not write a duplicate (latch is now `written`).
    const auto third = h.get("/admin/api/v1/exports/" + sub.id,
                             ExportHarness::caller(ControlSet::Admin),
                             "s-l1");
    BOOST_REQUIRE_EQUAL(third.result_int(), 200);
    BOOST_TEST(completedRows() == 1u);
}
