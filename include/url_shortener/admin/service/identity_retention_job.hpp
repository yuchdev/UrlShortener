#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include <soci/soci.h>

#include "url_shortener/observability/logger.hpp"

namespace url_shortener
{
namespace admin
{

class PersistentAuditSink;

/**
 * @brief Outcome of one @ref IdentityRetentionJob::Run pass, for tests and
 * observability (T-179).
 */
struct IdentityRetentionResult
{
    ///< `false` when `retention_days <= 0` (defensively disabled): no cutoff is
    ///< computed and no delete is attempted. The startup floor normally keeps
    ///< this `true`; the flag is defense in depth against a "delete
    ///< everything".
    bool enabled = false;

    ///< The computed exclusive cutoff (`now - retention_days*86400`, epoch
    ///< seconds); meaningful only when @ref enabled.
    std::int64_t cutoff_epoch_s = 0;

    ///< Rows deleted from `tracking_event` this pass.
    std::size_t tracking_deleted = 0;

    ///< Rows deleted from `fingerprint_signal` this pass.
    std::size_t signal_deleted = 0;

    ///< Rows deleted from `fingerprint_regeneration_event` this pass.
    std::size_t regeneration_deleted = 0;

    ///< `true` when any bounded batch failed (logged + counted; never throws).
    bool error = false;
};

/**
 * @brief Background time-based retention for the identity/tracking tables this
 * task owns (ADR 0004 §12, Task 05.0; threat model T-179).
 *
 * Deletes `tracking_event`, `fingerprint_signal`, and
 * `fingerprint_regeneration_event` rows older than
 * `--admin-identity-retention-days` (floor 7, enforced at startup) in bounded
 * batches, using an injected clock. The identity **summaries**
 * (`visitor_profile`/`fingerprint`/`ip_address`) are retained while referenced
 * (they are not time-expired here). Retention expiry is the milestone's erasure
 * mechanism — there is **no** per-subject purge command (documented
 * limitation).
 *
 * The pass runs on this object's **own** dedicated thread (never the admin
 * `io_context` thread) and writes **one** values-free summary audit row per
 * pass (counts only, `admin.identity_retention`), and only when something was
 * deleted, so an idle system never grows the trail. A delete failure is logged
 * + counted and never blocks requests (`Run` is `noexcept`).
 *
 * @par Connection contract
 * The job opens and owns its **own** SOCI session to the identity store (a
 * separate connection with a SQLite `busy_timeout`), so a bounded delete never
 * races the admin thread's repositories; small batches bound the
 * cross-connection writer-lock wait.
 *
 * Lifetime: borrows the summary sink by reference; it must outlive this job.
 * The job must be stopped (its thread joined) before the sink is destroyed —
 * the destructor does so.
 */
class IdentityRetentionJob
{
public:
    /**
     * @brief Injectable epoch-seconds clock (tests drive "now" with a
     * `ManualClock`-style callable).
     */
    using Clock = std::function<std::int64_t()>;

    /**
     * @brief Opens the identity-store session and stores the retention policy.
     * @param dsn The identity-store DSN (SQLite path or PostgreSQL connection
     * string); never logged.
     * @param summary_sink The sink used to append the per-pass summary row into
     * `admin_audit_log`; borrowed, must outlive this job.
     * @param retention_days Age threshold in days; a row older than this is
     * eligible. A non-positive value defensively disables the pass (startup
     * validation normally enforces the 7-day floor first).
     * @param batch_limit Maximum rows per bounded delete batch; `0` is treated
     * as `1` so a pass always makes progress without an unbounded delete.
     * @param now Epoch-seconds clock; empty selects the system clock.
     * @param logger Logger for delete-failure markers; copied by value.
     * @throws soci::soci_error when the session cannot be opened.
     */
    IdentityRetentionJob(const std::string& dsn,
                         PersistentAuditSink& summary_sink,
                         int retention_days,
                         std::size_t batch_limit,
                         Clock now = {},
                         observability::Logger logger =
                             observability::Logger("identity_retention"));

    /**
     * @brief Stops the background thread (if running) and joins it.
     */
    ~IdentityRetentionJob();

    IdentityRetentionJob(const IdentityRetentionJob&) = delete;
    IdentityRetentionJob& operator=(const IdentityRetentionJob&) = delete;

    /**
     * @brief Runs one retention pass across the three time-expiring tables;
     * never throws.
     *
     * A no-op (`enabled == false`) when `retention_days <= 0`. Otherwise
     * computes the cutoff from the injected clock, drains each table in bounded
     * batches, emits one `admin.identity_retention` summary row **iff** at
     * least one row was deleted, and returns what happened.
     * @return The populated @ref IdentityRetentionResult.
     */
    IdentityRetentionResult Run() noexcept;

    /**
     * @brief Starts the background thread that calls @ref Run once per @p
     * period.
     *
     * The first pass fires after one @p period (not immediately). It is a
     * programming error to call @ref start twice without an intervening
     * @ref stop.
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
     * @brief Drains one table (by its age column) in bounded batches up to the
     * cutoff.
     * @param table The fixed table-name literal (never client text).
     * @param age_column The fixed age-column literal
     * (`occurred_at`/`created_at`).
     * @param cutoff The exclusive epoch-seconds cutoff.
     * @param[out] total Receives the total rows removed from this table.
     * @return `true` when the table drained without a backend error; `false`
     * when a batch failed (draining stopped).
     */
    bool drainTable(const char* table,
                    const char* age_column,
                    std::int64_t cutoff,
                    std::size_t* total) noexcept;

    /**
     * @brief Appends the one count-only summary row for a pass.
     * @param result The pass result (counts + cutoff).
     */
    void emitSummary(const IdentityRetentionResult& result) noexcept;

    ///< `true` when @ref session_ addresses PostgreSQL; `false` for SQLite.
    bool is_postgres_ = false;

    ///< Serializes deletes on the owned session (single-threaded pass, but kept
    ///< for defense in depth).
    std::mutex session_mutex_;

    ///< The owned identity-store session.
    soci::session session_;

    ///< Sink for the per-pass summary row; borrowed, must outlive this job.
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

    ///< Wakes the background thread on @ref stop.
    std::condition_variable cv_;

    ///< `true` once @ref stop was requested.
    bool stop_ = false;

    ///< The background pass thread; joinable only while running.
    std::thread thread_;
};

}  // namespace admin
}  // namespace url_shortener
