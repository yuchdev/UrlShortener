#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

#include <algorithm>
#include <cstddef>

#include "url_shortener/storage/admin_audit_sanitize.hpp"

namespace url_shortener::storage::inmemory
{

namespace
{

/**
 * @brief Whether a stored row satisfies every (ANDed) filter in @p query.
 * @param row The stored audit row.
 * @param query The filter parameters.
 * @return `true` when the row matches all set filters.
 */
bool matches(const AdminAuditRecord& row, const AdminAuditQuery& query)
{
    if (query.from && row.occurred_at < *query.from) {
        return false;
    }
    if (query.to && row.occurred_at > *query.to) {
        return false;
    }
    if (query.user && row.console_user != *query.user) {
        return false;
    }
    if (query.action && row.action != *query.action) {
        return false;
    }
    if (query.result && row.result != *query.result) {
        return false;
    }
    if (query.target_type
        && (!row.target_type || *row.target_type != *query.target_type))
    {
        return false;
    }
    if (query.target_id && row.target_id != *query.target_id) {
        return false;
    }
    return true;
}

}  // namespace

bool InMemoryAdminAuditRepository::append(const AdminAuditRecord& record,
                                          std::string* /*error*/)
{
    std::lock_guard<std::mutex> lock(mutex_);
    AdminAuditRecord row = sanitizeAuditRecord(record);
    if (row.id.empty()) {
        row.id = "mem-" + std::to_string(next_id_++);
    }
    rows_.push_back(std::move(row));
    return true;
}

bool InMemoryAdminAuditRepository::query(const AdminAuditQuery& query,
                                         AdminAuditPage* out,
                                         std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    // Collect matches newest-first. rows_ is in insertion (chronological)
    // order; reverse-iterate so later inserts come first. Ties on occurred_at
    // keep insertion order's reverse (a stable, deterministic ordering).
    std::vector<const AdminAuditRecord*> matched;
    for (auto it = rows_.rbegin(); it != rows_.rend(); ++it) {
        if (matches(*it, query)) {
            matched.push_back(&(*it));
        }
    }
    std::stable_sort(matched.begin(),
                     matched.end(),
                     [](const AdminAuditRecord* a, const AdminAuditRecord* b)
                     { return a->occurred_at > b->occurred_at; });

    out->items.clear();
    out->total = matched.size();

    const std::size_t begin = std::min(query.offset, matched.size());
    std::size_t end = matched.size();
    if (query.limit != 0) {
        end = std::min(begin + query.limit, matched.size());
    }
    for (std::size_t i = begin; i < end; ++i) {
        out->items.push_back(*matched[i]);
    }
    return true;
}

bool InMemoryAdminAuditRepository::deleteOlderThan(std::int64_t cutoff_epoch_s,
                                                   std::size_t max_rows,
                                                   std::size_t* deleted,
                                                   std::string* /*error*/)
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t removed = 0;
    // rows_ is in insertion (chronological) order; sweep front-to-back so the
    // oldest strictly-older rows are removed first, bounded by max_rows.
    for (auto it = rows_.begin();
         it != rows_.end() && removed < max_rows;)
    {
        if (it->occurred_at < cutoff_epoch_s) {
            it = rows_.erase(it);
            ++removed;
        }
        else {
            ++it;
        }
    }
    if (deleted != nullptr) {
        *deleted = removed;
    }
    return true;
}

}  // namespace url_shortener::storage::inmemory
