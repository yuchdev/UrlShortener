#include "url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp"

#include <algorithm>
#include <utility>

namespace url_shortener
{
namespace storage
{

namespace
{

/**
 * @brief Orders two profiles by the requested sort field (ascending direction).
 * @param a Left row.
 * @param b Right row.
 * @param sort_by The sort field.
 * @return `true` when @p a sorts before @p b ascending.
 */
bool lessBy(const VisitorProfileRecord& a,
            const VisitorProfileRecord& b,
            VisitorSortBy sort_by)
{
    switch (sort_by) {
        case VisitorSortBy::first_seen_at:
            return a.first_seen_at < b.first_seen_at;
        case VisitorSortBy::redirect_count:
            return a.redirect_count < b.redirect_count;
        case VisitorSortBy::current_risk_score:
            return a.current_risk_score < b.current_risk_score;
        case VisitorSortBy::last_seen_at:
            break;
    }
    return a.last_seen_at < b.last_seen_at;
}

}  // namespace

void InMemoryVisitorProfileRepository::setProfiles(
    std::vector<VisitorProfileRecord> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_profiles_ = std::move(rows);
}

void InMemoryVisitorProfileRepository::setRelatedFingerprints(
    const std::string& visitor_id, std::vector<RelatedFingerprint> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_fingerprints_[visitor_id] = std::move(rows);
}

void InMemoryVisitorProfileRepository::setRelatedIps(
    const std::string& visitor_id, std::vector<RelatedIp> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_ips_[visitor_id] = std::move(rows);
}

void InMemoryVisitorProfileRepository::setRelatedEvents(
    const std::string& visitor_id, std::vector<RelatedEvent> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_events_[visitor_id] = std::move(rows);
}

bool InMemoryVisitorProfileRepository::List(const VisitorListQuery& query,
                                            VisitorListPage* out,
                                            std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);

    // Exact-match risk_level filter only (no free text / no LIKE; T-170).
    std::vector<VisitorProfileRecord> matched;
    matched.reserve(m_profiles_.size());
    for (const VisitorProfileRecord& row : m_profiles_) {
        if (!query.risk_level.empty() && row.current_risk_level != query.risk_level) {
            continue;
        }
        matched.push_back(row);
    }

    std::stable_sort(matched.begin(), matched.end(),
                     [&](const VisitorProfileRecord& a,
                         const VisitorProfileRecord& b)
                     {
                         const bool less = lessBy(a, b, query.sort_by);
                         const bool greater = lessBy(b, a, query.sort_by);
                         if (less == greater) {
                             // Equal on the sort key: stable tie-break by id.
                             return a.id < b.id;
                         }
                         return query.descending ? greater : less;
                     });

    out->items.clear();
    out->total = static_cast<std::uint64_t>(matched.size());
    for (std::size_t i = query.offset;
         i < matched.size() && out->items.size() < query.limit; ++i)
    {
        out->items.push_back(matched[i]);
    }
    return true;
}

bool InMemoryVisitorProfileRepository::GetById(const std::string& id,
                                               VisitorProfileRecord* out,
                                               bool* found,
                                               std::string* /*error*/)
{
    if (out == nullptr || found == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (const VisitorProfileRecord& row : m_profiles_) {
        if (row.id == id) {
            *out = row;
            *found = true;
            return true;
        }
    }
    *found = false;
    return true;
}

bool InMemoryVisitorProfileRepository::ListRelated(const std::string& id,
                                                   VisitorRelation relation,
                                                   std::size_t offset,
                                                   std::size_t limit,
                                                   VisitorRelatedPage* out,
                                                   std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    out->fingerprints.clear();
    out->ips.clear();
    out->events.clear();
    out->total = 0;

    switch (relation) {
        case VisitorRelation::fingerprints: {
            const auto it = m_fingerprints_.find(id);
            if (it == m_fingerprints_.end()) {
                return true;
            }
            out->total = static_cast<std::uint64_t>(it->second.size());
            for (std::size_t i = offset;
                 i < it->second.size() && out->fingerprints.size() < limit; ++i)
            {
                out->fingerprints.push_back(it->second[i]);
            }
            return true;
        }
        case VisitorRelation::ips: {
            const auto it = m_ips_.find(id);
            if (it == m_ips_.end()) {
                return true;
            }
            out->total = static_cast<std::uint64_t>(it->second.size());
            for (std::size_t i = offset;
                 i < it->second.size() && out->ips.size() < limit; ++i)
            {
                out->ips.push_back(it->second[i]);
            }
            return true;
        }
        case VisitorRelation::events: {
            const auto it = m_events_.find(id);
            if (it == m_events_.end()) {
                return true;
            }
            out->total = static_cast<std::uint64_t>(it->second.size());
            for (std::size_t i = offset;
                 i < it->second.size() && out->events.size() < limit; ++i)
            {
                out->events.push_back(it->second[i]);
            }
            return true;
        }
    }
    return true;
}

bool InMemoryVisitorProfileRepository::Upsert(
    const VisitorProfileRecord& record, std::string* error)
{
    if (record.id.empty()) {
        if (error != nullptr) {
            *error = "visitor profile id is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (VisitorProfileRecord& row : m_profiles_) {
        if (row.id == record.id) {
            row = record;
            return true;
        }
    }
    m_profiles_.push_back(record);
    return true;
}

bool InMemoryVisitorProfileRepository::BumpCounters(
    const std::string& id,
    const VisitorCounterDelta& delta,
    bool* found,
    std::string* error)
{
    if (found == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    if (id.empty()) {
        if (error != nullptr) {
            *error = "visitor profile id is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (VisitorProfileRecord& row : m_profiles_) {
        if (row.id != id) {
            continue;
        }
        // Accumulate (never clobber); the mutex makes the read-modify-write
        // atomic with respect to other adapter calls.
        row.redirect_count += delta.redirect_count;
        row.known_fingerprint_count += delta.known_fingerprint_count;
        row.known_ip_count += delta.known_ip_count;
        row.regeneration_attempt_count += delta.regeneration_attempt_count;
        if (delta.last_seen_at > row.last_seen_at) {
            row.last_seen_at = delta.last_seen_at;
        }
        *found = true;
        return true;
    }
    *found = false;
    return true;
}

}  // namespace storage
}  // namespace url_shortener
