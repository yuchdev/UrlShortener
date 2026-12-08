#define BOOST_TEST_MODULE admin_audit_retention_job
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/service/admin_audit_retention_job.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/i_admin_audit_repository.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: unit (the time-only, bounded audit retention job, T-194).
// Scenario: with an injected clock, rows older than now-retention_days are
//   deleted in bounded batches from BOTH trails and newer rows kept; exactly
//   one count-only summary row per trail is emitted, and ONLY when that trail
//   deleted something; a disabled (<=0) window is a no-op; a failing repository
//   neither crashes nor spins.
// Boundaries: a row exactly at the cutoff (retained), an idle system (no
// summary
//   row), days==0, a repository whose deleteOlderThan always fails.
// On failure first check: AdminAuditRetentionJob::Run / drainTrail in
//   admin_audit_retention_job.cpp.

using url_shortener::admin::AdminAuditRetentionJob;
using url_shortener::admin::AdminAuditRetentionResult;
using url_shortener::admin::PersistentAuditSink;
using url_shortener::storage::AdminAuditPage;
using url_shortener::storage::AdminAuditQuery;
using url_shortener::storage::AdminAuditRecord;
using url_shortener::storage::IAdminAuditRepository;
using url_shortener::storage::inmemory::InMemoryAdminAuditRepository;

namespace
{

constexpr std::int64_t k_now = 1'000'000'000;
constexpr std::int64_t k_day = 86400;

AdminAuditRecord adminRow(std::int64_t ts,
                          const std::string& action = "user.create")
{
    AdminAuditRecord r;
    r.occurred_at = ts;
    r.console_user = "admin";
    r.transport = "admin";
    r.action = action;
    r.result = "ok";
    return r;
}

std::size_t countAction(IAdminAuditRepository& repo, const std::string& action)
{
    AdminAuditQuery q;
    q.action = action;
    AdminAuditPage page;
    std::string error;
    repo.query(q, &page, &error);
    return page.total;
}

std::size_t totalRows(IAdminAuditRepository& repo)
{
    AdminAuditQuery q;
    AdminAuditPage page;
    std::string error;
    repo.query(q, &page, &error);
    return page.total;
}

void createAuthTable(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS auth_audit_log ("
          "id TEXT PRIMARY KEY, client_id TEXT, username TEXT, user_id TEXT,"
          "action TEXT NOT NULL, result TEXT NOT NULL, reason TEXT,"
          "created_at INTEGER NOT NULL);";
}

void seedAuthRow(soci::session& db, const std::string& id, long long created_at)
{
    db << "INSERT INTO auth_audit_log(id, action, result, created_at) "
          "VALUES(:id, 'login.failure', 'failure', :c)",
        soci::use(id), soci::use(created_at);
}

long long authCount(soci::session& db)
{
    long long n = 0;
    db << "SELECT COUNT(*) FROM auth_audit_log", soci::into(n);
    return n;
}

}  // namespace

BOOST_AUTO_TEST_CASE(deletes_old_rows_in_batches_keeps_newer_and_summarizes)
{
    InMemoryAdminAuditRepository admin_repo;
    soci::session auth_db(soci::sqlite3, ":memory:");
    createAuthTable(auth_db);
    AuthAuditLogRepository auth_repo(auth_db);
    PersistentAuditSink sink(admin_repo,
                             url_shortener::observability::Logger("test"));

    const std::int64_t cutoff = k_now - 30 * k_day;
    std::string error;
    // 4 strictly-older admin rows, 2 newer, 1 EXACTLY at the cutoff (retained).
    for (int i = 0; i < 4; ++i) {
        admin_repo.append(adminRow(cutoff - 100 - i), &error);
    }
    admin_repo.append(adminRow(cutoff), &error);  // retained (not < cutoff)
    admin_repo.append(adminRow(cutoff + 500), &error);  // retained
    admin_repo.append(adminRow(cutoff + 900), &error);  // retained
    // 3 old auth rows, 2 newer.
    seedAuthRow(auth_db, "a1", cutoff - 50);
    seedAuthRow(auth_db, "a2", cutoff - 40);
    seedAuthRow(auth_db, "a3", cutoff - 30);
    seedAuthRow(auth_db, "a4", cutoff + 10);
    seedAuthRow(auth_db, "a5", cutoff + 20);

    // Small batch (2) exercises the bounded multi-pass drain.
    std::int64_t now = k_now;
    AdminAuditRetentionJob job(
        admin_repo, auth_repo, sink, 30, 2, [&now] { return now; });
    const AdminAuditRetentionResult result = job.Run();

    BOOST_TEST(result.enabled);
    BOOST_TEST(result.cutoff_epoch_s == cutoff);
    BOOST_TEST(result.admin_deleted == 4U);
    BOOST_TEST(result.auth_deleted == 3U);
    BOOST_TEST(!result.admin_error);
    BOOST_TEST(!result.auth_error);

    // auth trail keeps the 2 newer rows.
    BOOST_TEST(authCount(auth_db) == 2);
    // admin trail keeps 3 rows + 2 summary rows (one per trail).
    BOOST_TEST(countAction(admin_repo, "admin.audit_retention") == 2U);
    BOOST_TEST(totalRows(admin_repo) == 5U);
}

BOOST_AUTO_TEST_CASE(idle_system_emits_no_summary_row)
{
    InMemoryAdminAuditRepository admin_repo;
    soci::session auth_db(soci::sqlite3, ":memory:");
    createAuthTable(auth_db);
    AuthAuditLogRepository auth_repo(auth_db);
    PersistentAuditSink sink(admin_repo,
                             url_shortener::observability::Logger("test"));

    std::string error;
    // All rows are newer than the cutoff -> nothing to delete.
    admin_repo.append(adminRow(k_now - 10), &error);
    seedAuthRow(auth_db, "a1", k_now - 10);

    std::int64_t now = k_now;
    AdminAuditRetentionJob job(
        admin_repo, auth_repo, sink, 30, 100, [&now] { return now; });
    const AdminAuditRetentionResult result = job.Run();

    BOOST_TEST(result.admin_deleted == 0U);
    BOOST_TEST(result.auth_deleted == 0U);
    // No summary row: an idle system never grows the trail.
    BOOST_TEST(countAction(admin_repo, "admin.audit_retention") == 0U);
    BOOST_TEST(totalRows(admin_repo) == 1U);
}

BOOST_AUTO_TEST_CASE(non_positive_window_is_disabled_no_op)
{
    InMemoryAdminAuditRepository admin_repo;
    soci::session auth_db(soci::sqlite3, ":memory:");
    createAuthTable(auth_db);
    AuthAuditLogRepository auth_repo(auth_db);
    PersistentAuditSink sink(admin_repo,
                             url_shortener::observability::Logger("test"));

    std::string error;
    admin_repo.append(adminRow(1), &error);  // ancient row
    seedAuthRow(auth_db, "a1", 1);

    std::int64_t now = k_now;
    AdminAuditRetentionJob job(
        admin_repo, auth_repo, sink, 0, 100, [&now] { return now; });
    const AdminAuditRetentionResult result = job.Run();

    BOOST_TEST(!result.enabled);
    BOOST_TEST(result.admin_deleted == 0U);
    BOOST_TEST(totalRows(admin_repo) == 1U);  // the ancient row is untouched
    BOOST_TEST(authCount(auth_db) == 1);
}

namespace
{

/// A repository whose deleteOlderThan always fails, to prove a failing backend
/// neither crashes nor spins.
class FailingAdminRepo : public IAdminAuditRepository
{
public:
    bool append(const AdminAuditRecord&, std::string*) override { return true; }
    bool query(const AdminAuditQuery&,
               AdminAuditPage* out,
               std::string*) override
    {
        if (out != nullptr) {
            *out = AdminAuditPage {};
        }
        return true;
    }
    bool deleteOlderThan(std::int64_t,
                         std::size_t,
                         std::size_t* deleted,
                         std::string* error) override
    {
        if (deleted != nullptr) {
            *deleted = 0;
        }
        if (error != nullptr) {
            *error = "backend down";
        }
        return false;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(failing_repository_does_not_crash_or_spin)
{
    FailingAdminRepo admin_repo;
    soci::session auth_db(soci::sqlite3, ":memory:");
    createAuthTable(auth_db);
    AuthAuditLogRepository auth_repo(auth_db);
    PersistentAuditSink sink(admin_repo,
                             url_shortener::observability::Logger("test"));

    std::int64_t now = k_now;
    AdminAuditRetentionJob job(
        admin_repo, auth_repo, sink, 30, 2, [&now] { return now; });
    // Returns promptly (no infinite retry on a failing batch) and reports the
    // error without throwing.
    const AdminAuditRetentionResult result = job.Run();
    BOOST_TEST(result.enabled);
    BOOST_TEST(result.admin_error);
    BOOST_TEST(result.admin_deleted == 0U);
}

namespace
{

/// An admin repository whose first `deleteOlderThan` batch parks on a release
/// gate, so a multi-batch drain is observably IN PROGRESS when `stop()` is
/// called. It reports a full batch for the first few calls (so `drainTrail`
/// loops) and zero afterwards (so the drain terminates once released).
class BlockingAdminRepo : public IAdminAuditRepository
{
public:
    bool append(const AdminAuditRecord&, std::string*) override { return true; }
    bool query(const AdminAuditQuery&,
               AdminAuditPage* out,
               std::string*) override
    {
        if (out != nullptr) {
            *out = AdminAuditPage {};
        }
        return true;
    }
    bool deleteOlderThan(std::int64_t,
                         std::size_t limit,
                         std::size_t* deleted,
                         std::string*) override
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!started_) {
            started_ = true;
            started_cv_.notify_all();
        }
        // Park until the test releases the drain; once released every batch
        // passes straight through (predicate stays true).
        release_cv_.wait(lock, [this] { return released_; });
        if (remaining_ > 0) {
            --remaining_;
            if (deleted != nullptr) {
                *deleted = limit;  // full batch -> drainTrail loops
            }
        }
        else if (deleted != nullptr) {
            *deleted = 0;  // < limit -> drain terminates
        }
        return true;
    }

    void waitStarted()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        started_cv_.wait(lock, [this] { return started_; });
    }

    void release()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            released_ = true;
        }
        release_cv_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable started_cv_;
    std::condition_variable release_cv_;
    bool started_ = false;
    bool released_ = false;
    std::size_t remaining_ = 3;  // three full batches, then drained
};

}  // namespace

// 8(c): stop() requested while a multi-batch drain is in progress returns
// promptly and joins the background thread cleanly (no deadlock, no hang,
// no second pass). Deterministic via a release gate - the only wall-clock wait
// is the job's minimum one-second first-pass delay.
BOOST_AUTO_TEST_CASE(stop_during_multi_batch_drain_joins_cleanly)
{
    BlockingAdminRepo admin_repo;
    soci::session auth_db(soci::sqlite3, ":memory:");
    createAuthTable(auth_db);
    AuthAuditLogRepository auth_repo(auth_db);
    PersistentAuditSink sink(admin_repo,
                             url_shortener::observability::Logger("test"));

    std::int64_t now = k_now;
    AdminAuditRetentionJob job(
        admin_repo, auth_repo, sink, 30, 2, [&now] { return now; });
    job.start(std::chrono::seconds(1));

    // Block here until the background drain has entered its first batch.
    admin_repo.waitStarted();

    // Request stop from another thread (stop() joins, so it blocks until the
    // in-flight drain completes), then release the parked drain.
    const auto t0 = std::chrono::steady_clock::now();
    std::thread stopper([&job] { job.stop(); });
    admin_repo.release();
    stopper.join();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0)
            .count();

    // The join completed well within a generous bound (it did not spin for
    // another full period or deadlock on the parked batch).
    BOOST_TEST(elapsed_ms < 10000);
    // Idempotent: a second stop() on the already-stopped job is a no-op.
    BOOST_CHECK_NO_THROW(job.stop());
}
