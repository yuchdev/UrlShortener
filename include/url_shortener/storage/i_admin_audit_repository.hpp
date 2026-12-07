#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "url_shortener/storage/admin_audit_record.hpp"

namespace url_shortener::storage
{

/**
 * @brief Port for persisting and querying the unified admin audit trail,
 * `admin_audit_log` (ADR 0004 §8/§12).
 *
 * Ports-and-adapters, `bool` + `*error` convention (CLAUDE.md): expected
 * conditions never throw; a method returns `false` and writes a fixed,
 * value-free message to `*error` on failure. Two adapters ship: an in-memory
 * one (`InMemoryAdminAuditRepository`) and a SQL one
 * (`SqlAdminAuditRepository`, SQLite + PostgreSQL via SOCI), both run against
 * the shared contract suite.
 *
 * The table is **explicitly OUT** of the `db.*` allowlist (which stays `links`,
 * `click_events`, `jobs`): it holds auth-adjacent data and is reachable only
 * through the typed `audit.list` command (Task 07.0). No argument value or
 * secret ever reaches a row (contract C6).
 *
 * @note Retention/cleanup of `admin_audit_log` (default 365 days, ADR 0004 §12)
 * is driven by the Task 07.0 @ref url_shortener::admin::AdminAuditRetentionJob,
 * which calls @ref deleteOlderThan (the time-only bounded delete added here).
 * The job owns the scheduling, floor and summary-row policy; this port only
 * appends, queries, and performs the bounded time-only delete it is asked for.
 */
class IAdminAuditRepository
{
public:
    /**
     * @brief Virtual destructor; adapters are held through this base.
     */
    virtual ~IAdminAuditRepository() = default;

    /**
     * @brief Appends one audit row.
     *
     * When @p record `.id` is empty the adapter assigns a fresh opaque id.
     * Every stored field is control-byte-stripped by the adapter (defense in
     * depth; the caller is also expected to pass value-free fields). A
     * best-effort writer (e.g. @ref url_shortener::admin::PersistentAuditSink)
     * logs a failure but never aborts the already-committed action.
     *
     * @param record The row to append; `id` may be empty (assigned on write).
     * @param[out] error If non-null and the append fails, receives a fixed,
     * value-free message describing the failure (a backend/repository error);
     * left untouched on success. Never set for an expected-success append.
     * @return `true` when the row was stored; `false` on a backend failure
     * (with @p error set when non-null).
     */
    virtual bool append(const AdminAuditRecord& record,
                        std::string* error) = 0;

    /**
     * @brief Queries the trail for `audit.list` (Task 07.0).
     *
     * Applies the (ANDed) filters in @p query, orders newest-first, and returns
     * the `offset`/`limit` window plus the total matching count. Implemented and
     * contract-tested here so the repository is complete even before Task 07.0
     * wires the command.
     *
     * @param query The filter/paging parameters.
     * @param[out] out Receives the page on success; must be non-null. Left
     * unmodified on failure.
     * @param[out] error If non-null and the query fails, receives a fixed,
     * value-free message (`"invalid argument"` when @p out is null, or a
     * backend/repository error); left untouched on success.
     * @return `true` when @p out was populated; `false` when @p out is null or a
     * backend failure occurred (with @p error set when non-null).
     */
    virtual bool query(const AdminAuditQuery& query,
                       AdminAuditPage* out,
                       std::string* error) = 0;

    /**
     * @brief Deletes rows strictly older than @p cutoff_epoch_s, at most
     * @p max_rows per call (bounded batch), for time-only retention (T-194).
     *
     * The **only** mutation path on this otherwise append-only trail. It is
     * deliberately time-only and operator-uninfluenced: no filter, no predicate,
     * and no "delete all" — the sole caller is the background
     * @ref url_shortener::admin::AdminAuditRetentionJob (never a command, never
     * reachable from `audit.list`). The bounded batch keeps a pass from holding
     * the single SQLite writer for long; the caller loops until a pass removes
     * fewer than @p max_rows (or an error) to drain a backlog in small steps.
     * Runs against the existing `occurred_at` index.
     *
     * @param cutoff_epoch_s Exclusive upper bound: a row is removed only when
     * its `occurred_at` is **strictly less** than this epoch-seconds value, so a
     * row exactly at the cutoff is retained.
     * @param max_rows Maximum number of rows to delete in this call. `0` deletes
     * nothing and reports `*deleted == 0` (a defensive no-op, never "delete
     * all").
     * @param[out] deleted If non-null, receives the number of rows removed by
     * this call (`0` when none matched or @p max_rows was `0`); left unchanged on
     * failure.
     * @param[out] error If non-null and the delete fails, receives a fixed,
     * value-free message describing the backend/repository failure; left
     * untouched on success.
     * @return `true` when the (possibly empty) delete completed and @p deleted
     * was written; `false` on a backend failure (with @p error set when
     * non-null).
     */
    virtual bool deleteOlderThan(std::int64_t cutoff_epoch_s,
                                 std::size_t max_rows,
                                 std::size_t* deleted,
                                 std::string* error) = 0;
};

}  // namespace url_shortener::storage
