#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

#include "url_shortener/observability/logger.hpp"

// Forward declaration: the job drives the broker's auth-trail delete through a
// retention-dedicated session held by the caller (see the threading note), so
// this header stays free of the security header.
class AuthAuditLogRepository;

namespace url_shortener
{
namespace storage
{
class IAdminAuditRepository;
}

namespace admin
{

class PersistentAuditSink;

/**
 * @brief Outcome of one @ref AdminAuditRetentionJob::Run pass, for tests and
 * observability (T-194).
 */
struct AdminAuditRetentionResult
{
    ///< `false` when `retention_days <= 0` (defensively disabled): no cutoff is
    ///< computed and no delete is attempted. `true` otherwise. The startup
    ///< floor normally keeps this `true`; the flag exists as defense in depth
    ///< so a mis-wired non-positive window can never drive a "delete
    ///< everything".
    bool enabled = false;

    ///< The computed exclusive cutoff (`now - retention_days*86400`,
    ///< epoch seconds); meaningful only when @ref enabled.
    std::int64_t cutoff_epoch_s = 0;

    ///< Rows deleted from `admin_audit_log` this pass (summed over the bounded
    ///< batches).
    std::size_t admin_deleted = 0;

    ///< Rows deleted from `auth_audit_log` this pass (summed over the bounded
    ///< batches).
    std::size_t auth_deleted = 0;

    ///< `true` when a bounded batch against `admin_audit_log` failed (logged
    ///< and counted; the pass stops draining that trail but never throws).
    bool admin_error = false;

    ///< `true` when a bounded batch against `auth_audit_log` failed.
    bool auth_error = false;
};

/**
 * @brief Background retention for the two audit trails (`admin_audit_log` and
 * the broker's `auth_audit_log`), decoupled from `IClickEventRepository` /
 * `AnalyticsConfig` (ADR 0004 §8/§12, threat model T-194).
 *
 * Unlike `analytics::RetentionCleanupJob` (hard-coupled to the click-event
 * repository), this job drives the time-only bounded delete each trail now
 * exposes: it computes `cutoff = now - retention_days*86400` and loops
 * `deleteOlderThan(cutoff, batch, ...)` on each trail until a pass removes
 * fewer than `batch` rows (or an error), then emits **one** summary audit row
 * per trail into `admin_audit_log` — but **only when that trail actually
 * deleted something**, so an idle system never grows the trail. The summary row
 * carries a **count only** (`admin.audit_retention`, `metadata_json = {trail,
 * deleted, cutoff}`), never a per-row dump. A delete failure is logged and
 * counted and never blocks requests (`Run` is `noexcept`).
 *
 * @par Threading / connection contract (read before wiring)
 * - The periodic pass runs on this object's **own dedicated thread** (started
 * by
 *   @ref start, stopped cleanly by @ref stop / the destructor) — never on the
 *   admin listener's `io_context` thread — so a bounded delete batch can never
 *   block admin request handling for long.
 * - The `admin_audit_log` repository passed in is the admin runtime's
 *   `SqlAdminAuditRepository`, which owns its **own** SQLite connection (a
 *   second connection to `admin_auth.db`) and serializes `append`/`query`/
 *   `deleteOlderThan` through its internal mutex, so a retention delete and an
 *   admin-thread append never run concurrently on that connection.
 * - The `auth_audit_log` repository passed in **must** wrap a session dedicated
 *   to the retention thread (never the admin request-path session shared by the
 *   credential/session repositories): `AuthAuditLogRepository` is not
 * internally synchronized, so sharing the request-path session across threads
 * would race.
 * - Small batches + the SQLite `busy_timeout` set on both connections bound the
 *   cross-connection writer-lock contention to a short wait, never a stall.
 *
 * Lifetime: borrows the two trail repositories and the summary sink by
 * reference; all three must outlive this job. The job must be stopped (join its
 * thread) before any of them is destroyed — the destructor does so.
 */
class AdminAuditRetentionJob
{
public:
    /**
     * @brief Injectable epoch-seconds clock, so tests drive "now" with a
     * `ManualClock` instead of the system clock.
     */
    using Clock = std::function<std::int64_t()>;

    /**
     * @brief Stores the trail references, the retention window, the batch size,
     * the clock and the logger.
     * @param admin_trail The `admin_audit_log` port (own connection); borrowed,
     * must outlive this job.
     * @param auth_trail The broker's `auth_audit_log` repository over a
     * retention-dedicated session (see the threading contract); borrowed, must
     * outlive this job.
     * @param summary_sink The sink used to append the per-trail summary rows
     * into `admin_audit_log`; borrowed, must outlive this job.
     * @param retention_days Age threshold in days; a row older than this is
     * eligible for deletion. A non-positive value defensively disables the pass
     * (startup validation normally enforces the 30-day floor first).
     * @param batch_limit Maximum rows deleted per bounded batch; `0` is treated
     * as `1` so a pass always makes progress without an unbounded delete.
     * @param now Epoch-seconds clock; empty selects the system clock.
     * @param logger Logger for delete-failure markers; copied by value.
     */
    AdminAuditRetentionJob(storage::IAdminAuditRepository& admin_trail,
                           AuthAuditLogRepository& auth_trail,
                           PersistentAuditSink& summary_sink,
                           int retention_days,
                           std::size_t batch_limit,
                           Clock now = {},
                           observability::Logger logger =
                               observability::Logger("admin_audit_retention"));

    /**
     * @brief Stops the background thread (if running) and joins it.
     */
    ~AdminAuditRetentionJob();

    AdminAuditRetentionJob(const AdminAuditRetentionJob&) = delete;
    AdminAuditRetentionJob& operator=(const AdminAuditRetentionJob&) = delete;

    /**
     * @brief Runs one retention pass across both trails; never throws.
     *
     * A no-op (returns `enabled == false`) when `retention_days <= 0`.
     * Otherwise computes the cutoff from the injected clock, drains each trail
     * in bounded batches, emits one `admin.audit_retention` summary row per
     * trail that deleted at least one row, and returns what happened. A trail's
     * delete failure sets its `*_error` flag, is logged + counted, and never
     * aborts the other trail or throws.
     * @return The populated @ref AdminAuditRetentionResult.
     */
    AdminAuditRetentionResult Run() noexcept;

    /**
     * @brief Starts the background thread that calls @ref Run once per @p
     * period.
     *
     * The thread waits @p period, runs a pass, and repeats until @ref stop. It
     * is a programming error to call @ref start twice without an intervening
     * @ref stop. The first pass fires after one @p period (not immediately), so
     * startup is not slowed by a delete sweep.
     * @param period Interval between passes; a non-positive value is treated as
     * one second.
     */
    void start(std::chrono::seconds period);

    /**
     * @brief Signals the background thread to stop and joins it; idempotent and
     * safe to call when never started. Never throws.
     */
    void stop() noexcept;

private:
    /**
     * @brief Drains one trail in bounded batches up to the cutoff.
     * @param deleter The per-trail bounded delete (returns `false` on failure).
     * @param cutoff The exclusive epoch-seconds cutoff.
     * @param[out] total Receives the total rows removed from this trail.
     * @return `true` when the trail drained without a backend error; `false`
     * when a batch failed (draining stopped).
     */
    bool drainTrail(
        const std::function<bool(
            std::int64_t, std::size_t, std::size_t*, std::string*)>& deleter,
        std::int64_t cutoff,
        std::size_t* total) noexcept;

    /**
     * @brief Appends one count-only summary row for a trail into
     * `admin_audit_log`.
     * @param trail_name The trail label (`"admin_audit_log"` /
     * `"auth_audit_log"`).
     * @param deleted Number of rows removed this pass (never per-row data).
     * @param cutoff The exclusive epoch-seconds cutoff used.
     */
    void emitSummary(const char* trail_name,
                     std::size_t deleted,
                     std::int64_t cutoff) noexcept;

    ///< The `admin_audit_log` trail; borrowed, must outlive this job.
    storage::IAdminAuditRepository& admin_trail_;

    ///< The `auth_audit_log` trail over a retention-dedicated session;
    ///< borrowed.
    AuthAuditLogRepository& auth_trail_;

    ///< Sink for the per-trail summary rows (into `admin_audit_log`); borrowed.
    PersistentAuditSink& summary_sink_;

    ///< Retention age threshold in days; `<= 0` disables the pass.
    int retention_days_;

    ///< Maximum rows per bounded delete batch (never `0` after construction).
    std::size_t batch_limit_;

    ///< Epoch-seconds clock; never null after construction.
    Clock now_;

    ///< Logger for delete-failure markers; owned by value.
    observability::Logger logger_;

    ///< Guards @ref stop_ for the background-thread wait/stop handshake.
    std::mutex mutex_;

    ///< Wakes the background thread on @ref stop so it exits promptly.
    std::condition_variable cv_;

    ///< `true` once @ref stop was requested; the thread exits its loop.
    bool stop_ = false;

    ///< The background pass thread; joinable only while running.
    std::thread thread_;
};

}  // namespace admin
}  // namespace url_shortener
