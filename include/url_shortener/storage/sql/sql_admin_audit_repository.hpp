#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

#include <soci/session.h>

#include "url_shortener/storage/i_admin_audit_repository.hpp"

namespace url_shortener::storage::sql
{

/**
 * @brief @ref IAdminAuditRepository backed by SQLite or PostgreSQL via SOCI
 * (ADR 0004 §12).
 *
 * The backend is selected from the DSN prefix (the same heuristic the other
 * SQL repositories use): a `postgresql://`/`postgres://` URI, or a string
 * containing `host=`/`dbname=`, opens PostgreSQL; everything else is SQLite (a
 * file path or `":memory:"`). `occurred_at` is stored as epoch-seconds
 * (`INTEGER` on SQLite, `BIGINT` on PostgreSQL) so the record's `std::int64_t`
 * round-trips without a timestamp conversion.
 *
 * The `admin_audit_log` schema (table + the three indexes of migration
 * `006_admin_audit_log`) is created idempotently in the constructor, following
 * the self-bootstrapping convention of `SqlClickEventRepository`; the
 * `006_admin_audit_log.sql` migration files are the normative reference.
 *
 * All statements are parametrized (no user text is concatenated into SQL - only
 * fixed column/order literals); every stored field is additionally
 * control-byte-stripped. Thread-safety: all public methods are serialized
 * through `mutex_`.
 */
class SqlAdminAuditRepository final : public IAdminAuditRepository
{
public:
    /**
     * @brief Opens the SOCI session and bootstraps the `admin_audit_log`
     * schema.
     * @param dsn For SQLite: a filesystem path or `":memory:"`. For PostgreSQL:
     * a libpq keyword/value or URI connection string (never embed credentials
     * in comments or source).
     * @throws soci::soci_error (or derived) if the connection or DDL fails (an
     * unrecoverable startup condition, not an expected repository error).
     */
    explicit SqlAdminAuditRepository(const std::string& dsn = ":memory:");

    /**
     * @brief Appends one row (see @ref IAdminAuditRepository::append).
     * @param record The row to append; a random opaque id is assigned when
     * `id` is empty.
     * @param[out] error Receives the SOCI exception message on a backend
     * failure; left untouched on success.
     * @return `true` on success; `false` on a SOCI exception.
     */
    bool append(const AdminAuditRecord& record, std::string* error) override;

    /**
     * @brief Queries the trail (see @ref IAdminAuditRepository::query).
     * @param query The filter/paging parameters.
     * @param[out] out Receives the page; must be non-null.
     * @param[out] error Receives `"invalid argument"` when @p out is null, or
     * the SOCI exception message on a backend failure.
     * @return `true` when @p out was populated; `false` otherwise.
     */
    bool query(const AdminAuditQuery& query,
               AdminAuditPage* out,
               std::string* error) override;

    /**
     * @brief Deletes rows strictly older than @p cutoff_epoch_s, at most
     * @p max_rows per call (see @ref IAdminAuditRepository::deleteOlderThan).
     *
     * Fully parametrized (`cutoff`/`limit` are bound, never concatenated) and
     * bounded via an `id IN (SELECT ... ORDER BY occurred_at LIMIT :limit)`
     * subquery that works identically on SQLite and PostgreSQL (neither
     * supports `DELETE ... LIMIT` portably). Serialized through @ref mutex_
     * against
     * @ref append / @ref query.
     * @param cutoff_epoch_s Exclusive upper bound on `occurred_at`.
     * @param max_rows Maximum rows to remove this call; `0` removes nothing.
     * @param[out] deleted If non-null, receives the number of rows removed.
     * @param[out] error Receives the SOCI exception message on a backend
     * failure.
     * @return `true` on success (with @p deleted written); `false` on a SOCI
     * exception.
     */
    bool deleteOlderThan(std::int64_t cutoff_epoch_s,
                         std::size_t max_rows,
                         std::size_t* deleted,
                         std::string* error) override;

private:
    /**
     * @brief Creates the `admin_audit_log` table and its three indexes.
     * @param is_postgres `true` to emit PostgreSQL DDL, `false` for SQLite.
     */
    void Bootstrap(bool is_postgres);

    ///< Single SOCI session for this repository instance; serialized by
    ///< @ref mutex_.
    soci::session session_;

    ///< `true` when connected to PostgreSQL; set in the constructor.
    bool is_postgres_ = false;

    ///< Guards @ref session_ for all public methods.
    mutable std::mutex mutex_;
};

}  // namespace url_shortener::storage::sql
