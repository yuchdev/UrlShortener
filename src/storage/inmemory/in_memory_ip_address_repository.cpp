#include <algorithm>
#include <utility>

#include "url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp"

namespace url_shortener
{
namespace storage
{

namespace
{

/**
 * @brief Orders two IP rows by the requested sort field (ascending).
 * @param a Left row.
 * @param b Right row.
 * @param sort_by The sort field.
 * @return `true` when @p a sorts before @p b ascending.
 */
bool lessBy(const IpRecord& a, const IpRecord& b, IpSortBy sort_by)
{
    switch (sort_by) {
        case IpSortBy::first_seen_at:
            return a.first_seen_at < b.first_seen_at;
        case IpSortBy::redirect_count:
            return a.redirect_count < b.redirect_count;
        case IpSortBy::current_risk_score:
            return a.current_risk_score < b.current_risk_score;
        case IpSortBy::last_seen_at:
            break;
    }
    return a.last_seen_at < b.last_seen_at;
}

}  // namespace

void InMemoryIpAddressRepository::setIps(std::vector<IpRecord> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_ips_ = std::move(rows);
}

void InMemoryIpAddressRepository::setRelatedEvents(
    const std::string& ip_id, std::vector<RelatedEvent> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_events_[ip_id] = std::move(rows);
}

void InMemoryIpAddressRepository::setRelatedFingerprints(
    const std::string& ip_id, std::vector<RelatedFingerprint> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_fingerprints_[ip_id] = std::move(rows);
}

void InMemoryIpAddressRepository::setRelatedVisitors(
    const std::string& ip_id, std::vector<RelatedVisitor> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_visitors_[ip_id] = std::move(rows);
}

bool InMemoryIpAddressRepository::List(const IpListQuery& query,
                                       IpListPage* out,
                                       std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);

    std::vector<IpRecord> matched;
    matched.reserve(m_ips_.size());
    for (const IpRecord& row : m_ips_) {
        if (!query.risk_level.empty()
            && row.current_risk_level != query.risk_level)
        {
            continue;
        }
        IpRecord view = row;
        view.ip_hash.clear();  // never surfaced (T-168/T-169)
        matched.push_back(std::move(view));
    }

    std::stable_sort(matched.begin(),
                     matched.end(),
                     [&](const IpRecord& a, const IpRecord& b)
                     {
                         const bool less = lessBy(a, b, query.sort_by);
                         const bool greater = lessBy(b, a, query.sort_by);
                         if (less == greater) {
                             return a.id < b.id;
                         }
                         return query.descending ? greater : less;
                     });

    out->items.clear();
    out->total = static_cast<std::uint64_t>(matched.size());
    for (std::size_t i = query.offset;
         i < matched.size() && out->items.size() < query.limit;
         ++i)
    {
        out->items.push_back(matched[i]);
    }
    return true;
}

bool InMemoryIpAddressRepository::GetById(const std::string& id,
                                          IpRecord* out,
                                          bool* found,
                                          std::string* /*error*/)
{
    if (out == nullptr || found == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (const IpRecord& row : m_ips_) {
        if (row.id == id) {
            *out = row;
            out->ip_hash.clear();  // never surfaced (T-168/T-169)
            *found = true;
            return true;
        }
    }
    *found = false;
    return true;
}

bool InMemoryIpAddressRepository::ListRelated(const std::string& id,
                                              IpRelation relation,
                                              std::size_t offset,
                                              std::size_t limit,
                                              IpRelatedPage* out,
                                              std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    out->events.clear();
    out->fingerprints.clear();
    out->visitors.clear();
    out->total = 0;

    switch (relation) {
        case IpRelation::events: {
            const auto it = m_events_.find(id);
            if (it == m_events_.end()) {
                return true;
            }
            out->total = static_cast<std::uint64_t>(it->second.size());
            for (std::size_t i = offset;
                 i < it->second.size() && out->events.size() < limit;
                 ++i)
            {
                out->events.push_back(it->second[i]);
            }
            return true;
        }
        case IpRelation::fingerprints: {
            const auto it = m_fingerprints_.find(id);
            if (it == m_fingerprints_.end()) {
                return true;
            }
            out->total = static_cast<std::uint64_t>(it->second.size());
            for (std::size_t i = offset;
                 i < it->second.size() && out->fingerprints.size() < limit;
                 ++i)
            {
                out->fingerprints.push_back(it->second[i]);
            }
            return true;
        }
        case IpRelation::visitors: {
            const auto it = m_visitors_.find(id);
            if (it == m_visitors_.end()) {
                return true;
            }
            out->total = static_cast<std::uint64_t>(it->second.size());
            for (std::size_t i = offset;
                 i < it->second.size() && out->visitors.size() < limit;
                 ++i)
            {
                out->visitors.push_back(it->second[i]);
            }
            return true;
        }
    }
    return true;
}

bool InMemoryIpAddressRepository::Upsert(const IpRecord& record,
                                         std::string* error)
{
    if (record.id.empty()) {
        if (error != nullptr) {
            *error = "ip id is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (IpRecord& row : m_ips_) {
        if (row.id == record.id) {
            row = record;
            return true;
        }
    }
    m_ips_.push_back(record);
    return true;
}

bool InMemoryIpAddressRepository::GetByIpHash(const std::string& ip_hash,
                                              IpRecord* out,
                                              bool* found,
                                              std::string* error)
{
    if (out == nullptr || found == nullptr) {
        return false;
    }
    if (ip_hash.empty()) {
        if (error != nullptr) {
            *error = "ip_hash is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (const IpRecord& row : m_ips_) {
        if (row.ip_hash == ip_hash) {
            // Write-path lookup: return the row verbatim (join key included) so
            // the worker reuses the stable surrogate id and counters.
            *out = row;
            *found = true;
            return true;
        }
    }
    *found = false;
    return true;
}

}  // namespace storage
}  // namespace url_shortener
