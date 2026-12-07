#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "url_shortener/security/auth_audit_log.hpp"

namespace soci
{
class session;
}

/**
 * @brief Append-only persistence layer for `auth_audit_log`.
 *
 * Lifetime: does not own `db`; the caller must keep the SOCI session
 * alive for at least as long as this object exists.
 */
class AuthAuditLogRepository
{
public:
    /**
     * @brief Stores a reference to the SOCI session used for all
     * subsequent queries.
     * @param db Open SOCI session to the application database; must
     * outlive this object.
     */
    explicit AuthAuditLogRepository(soci::session& db);

    /**
     * @brief Inserts one entry into `auth_audit_log`.
     *
     * A randomly generated hex ID and the current wall-clock time are
     * assigned automatically; the caller supplies the remaining fields.
     * @param action Action type; use an `AuditAction::*` constant.
     * @param result Outcome; use an `AuditResult::*` constant.
     * @param username If non-null, written to the `username` column;
     * otherwise the column is left `NULL`.
     * @param userId If non-null, written to the `user_id` column;
     * otherwise the column is left `NULL`.
     * @param clientId If non-null, written to the `client_id` column;
     * otherwise the column is left `NULL`.
     * @param reason If non-null, written to the `reason` column;
     * otherwise the column is left `NULL`.
     */
    void append(const std::string& action,
                const std::string& result,
                const std::string* username = nullptr,
                const std::string* userId = nullptr,
                const std::string* clientId = nullptr,
                const std::string* reason = nullptr);

    /**
     * @brief Deletes `auth_audit_log` rows strictly older than
     * @p cutoff_epoch_s, at most @p max_rows per call (T-194 parity).
     *
     * Time-only bounded retention for the broker's internal audit trail,
     * closing its previously-unbounded growth. Mirrors
     * @ref url_shortener::storage::IAdminAuditRepository::deleteOlderThan: no
     * filter, no predicate, no "delete all"; the only caller is the background
     * retention job. Bounded via an `id IN (SELECT ... ORDER BY created_at
     * LIMIT :limit)` subquery (portable SQLite/PostgreSQL), all inputs bound.
     * Runs against the existing `created_at` index.
     *
     * Thread-safety: this repository is **not** internally synchronized and
     * holds a `soci::session&`; the retention job must therefore pass it a
     * session dedicated to the retention thread (never the admin request-path
     * session), so the delete never races a concurrent `append`/read on a
     * shared connection.
     *
     * @param cutoff_epoch_s Exclusive upper bound: a row is removed only when
     * its `created_at` is strictly less than this epoch-seconds value.
     * @param max_rows Maximum rows to remove this call; `0` removes nothing.
     * @param[out] deleted If non-null, receives the number of rows removed.
     * @param[out] error If non-null and the delete fails, receives the SOCI
     * exception message; left untouched on success.
     * @return `true` on success (with @p deleted written); `false` on a backend
     * exception (with @p error set when non-null).
     */
    bool deleteOlderThan(std::int64_t cutoff_epoch_s,
                         std::size_t max_rows,
                         std::size_t* deleted,
                         std::string* error);

private:
    ///< SOCI session used for all INSERT statements. Not owned; must
    ///< outlive this object.
    soci::session& db_;
};
