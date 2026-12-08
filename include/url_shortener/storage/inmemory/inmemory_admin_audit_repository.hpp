#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "url_shortener/storage/i_admin_audit_repository.hpp"

namespace url_shortener::storage::inmemory
{

/**
 * @brief In-memory @ref IAdminAuditRepository, for tests and the shared
 * contract suite (ADR 0004 §12).
 *
 * Holds the appended rows in a `std::vector`, guarded by a mutex so it is safe
 * to call from multiple threads. `append` assigns a monotonic opaque id when
 * the record carries none and control-byte-strips every stored field; `query`
 * applies the ANDed filters, orders newest-first, and returns the paged window
 * plus the total matching count. Nothing is persisted across process restarts.
 */
class InMemoryAdminAuditRepository final : public IAdminAuditRepository
{
public:
    /**
     * @brief Constructs an empty in-memory trail.
     */
    InMemoryAdminAuditRepository() = default;

    /**
     * @brief Appends one row (see @ref IAdminAuditRepository::append).
     *
     * Always succeeds for this backend (no I/O), so @p error is never written.
     * @param record The row to append; a fresh id is assigned when `id` is
     * empty.
     * @param[out] error Unused by this backend; left untouched.
     * @return Always `true`.
     */
    bool append(const AdminAuditRecord& record, std::string* error) override;

    /**
     * @brief Queries the in-memory trail (see @ref
     * IAdminAuditRepository::query).
     * @param query The filter/paging parameters.
     * @param[out] out Receives the page; must be non-null.
     * @param[out] error Receives `"invalid argument"` when @p out is null.
     * @return `true` when @p out was populated; `false` when @p out is null.
     */
    bool query(const AdminAuditQuery& query,
               AdminAuditPage* out,
               std::string* error) override;

    /**
     * @brief Deletes in-memory rows strictly older than @p cutoff_epoch_s, at
     * most @p max_rows per call (see @ref
     * IAdminAuditRepository::deleteOlderThan).
     *
     * Removes the oldest matching rows first (so a bounded loop drains a
     * backlog chronologically). Always succeeds for this backend (no I/O), so
     * @p error is never written.
     * @param cutoff_epoch_s Exclusive upper bound on `occurred_at`.
     * @param max_rows Maximum rows to remove this call; `0` removes nothing.
     * @param[out] deleted If non-null, receives the number of rows removed.
     * @param[out] error Unused by this backend; left untouched.
     * @return Always `true`.
     */
    bool deleteOlderThan(std::int64_t cutoff_epoch_s,
                         std::size_t max_rows,
                         std::size_t* deleted,
                         std::string* error) override;

private:
    ///< Guards @ref rows_ and @ref next_id_ for concurrent access.
    std::mutex mutex_;

    ///< All appended rows in insertion (chronological) order.
    std::vector<AdminAuditRecord> rows_;

    ///< Monotonic source of opaque ids for records appended without one.
    std::uint64_t next_id_ = 1;
};

}  // namespace url_shortener::storage::inmemory
