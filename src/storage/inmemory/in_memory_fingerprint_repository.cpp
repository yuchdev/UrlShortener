#include <algorithm>
#include <utility>

#include "url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp"

namespace url_shortener
{
namespace storage
{

namespace
{

/**
 * @brief Orders two fingerprints by the requested sort field (ascending).
 * @param a Left row.
 * @param b Right row.
 * @param sort_by The sort field.
 * @return `true` when @p a sorts before @p b ascending.
 */
bool lessBy(const FingerprintRecord& a,
            const FingerprintRecord& b,
            FingerprintSortBy sort_by)
{
    switch (sort_by) {
        case FingerprintSortBy::first_seen_at:
            return a.first_seen_at < b.first_seen_at;
        case FingerprintSortBy::redirect_count:
            return a.redirect_count < b.redirect_count;
        case FingerprintSortBy::current_risk_score:
            return a.current_risk_score < b.current_risk_score;
        case FingerprintSortBy::confidence:
            return a.confidence < b.confidence;
        case FingerprintSortBy::last_seen_at:
            break;
    }
    return a.last_seen_at < b.last_seen_at;
}

}  // namespace

void InMemoryFingerprintRepository::setFingerprints(
    std::vector<FingerprintRecord> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_fingerprints_ = std::move(rows);
}

void InMemoryFingerprintRepository::setSignals(
    const std::string& fingerprint_id, std::vector<FingerprintSignal> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_signals_[fingerprint_id] = std::move(rows);
}

void InMemoryFingerprintRepository::setRelatedEvents(
    const std::string& fingerprint_id, std::vector<RelatedEvent> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_events_[fingerprint_id] = std::move(rows);
}

void InMemoryFingerprintRepository::setRelatedIps(
    const std::string& fingerprint_id, std::vector<RelatedIp> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_ips_[fingerprint_id] = std::move(rows);
}

void InMemoryFingerprintRepository::setRelatedRegenerations(
    const std::string& fingerprint_id, std::vector<RelatedRegeneration> rows)
{
    std::scoped_lock lock(m_mutex_);
    m_regenerations_[fingerprint_id] = std::move(rows);
}

bool InMemoryFingerprintRepository::List(const FingerprintListQuery& query,
                                         FingerprintListPage* out,
                                         std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);

    // Exact-match provider + risk_level filters only (no free text / no LIKE).
    std::vector<FingerprintRecord> matched;
    matched.reserve(m_fingerprints_.size());
    for (const FingerprintRecord& row : m_fingerprints_) {
        if (!query.provider.empty() && row.provider != query.provider) {
            continue;
        }
        if (!query.risk_level.empty()
            && row.current_risk_level != query.risk_level)
        {
            continue;
        }
        FingerprintRecord view = row;
        // Reads never surface the server-side hash join keys (T-168).
        view.fingerprint_hash.clear();
        view.visitor_id_hash.clear();
        matched.push_back(std::move(view));
    }

    std::stable_sort(matched.begin(),
                     matched.end(),
                     [&](const FingerprintRecord& a, const FingerprintRecord& b)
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

bool InMemoryFingerprintRepository::GetById(const std::string& id,
                                            FingerprintRecord* out,
                                            bool* found,
                                            std::string* /*error*/)
{
    if (out == nullptr || found == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (const FingerprintRecord& row : m_fingerprints_) {
        if (row.id == id) {
            *out = row;
            out->fingerprint_hash.clear();  // never surfaced (T-168)
            out->visitor_id_hash.clear();
            *found = true;
            return true;
        }
    }
    *found = false;
    return true;
}

bool InMemoryFingerprintRepository::ListSignals(
    const std::string& id,
    std::vector<FingerprintSignal>* out,
    std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    out->clear();
    const auto it = m_signals_.find(id);
    if (it != m_signals_.end()) {
        *out = it->second;
    }
    // Stable order by signal name, matching the SQL adapter's `ORDER BY
    // signal_name` (Task 06.0 defect 3).
    std::stable_sort(out->begin(),
                     out->end(),
                     [](const FingerprintSignal& a, const FingerprintSignal& b)
                     { return a.name < b.name; });
    return true;
}

bool InMemoryFingerprintRepository::ListRelated(const std::string& id,
                                                FingerprintRelation relation,
                                                std::size_t offset,
                                                std::size_t limit,
                                                FingerprintRelatedPage* out,
                                                std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    out->events.clear();
    out->ips.clear();
    out->regenerations.clear();
    out->total = 0;

    switch (relation) {
        case FingerprintRelation::events: {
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
        case FingerprintRelation::ips: {
            const auto it = m_ips_.find(id);
            if (it == m_ips_.end()) {
                return true;
            }
            out->total = static_cast<std::uint64_t>(it->second.size());
            for (std::size_t i = offset;
                 i < it->second.size() && out->ips.size() < limit;
                 ++i)
            {
                out->ips.push_back(it->second[i]);
            }
            return true;
        }
        case FingerprintRelation::regenerations: {
            const auto it = m_regenerations_.find(id);
            if (it == m_regenerations_.end()) {
                return true;
            }
            out->total = static_cast<std::uint64_t>(it->second.size());
            for (std::size_t i = offset;
                 i < it->second.size() && out->regenerations.size() < limit;
                 ++i)
            {
                out->regenerations.push_back(it->second[i]);
            }
            return true;
        }
    }
    return true;
}

bool InMemoryFingerprintRepository::Upsert(const FingerprintRecord& record,
                                           std::string* error)
{
    if (record.id.empty()) {
        if (error != nullptr) {
            *error = "fingerprint id is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (FingerprintRecord& row : m_fingerprints_) {
        if (row.id == record.id) {
            row = record;
            return true;
        }
    }
    m_fingerprints_.push_back(record);
    return true;
}

bool InMemoryFingerprintRepository::AppendSignal(
    const std::string& fingerprint_id,
    const FingerprintSignal& signal,
    long long /*created_at*/,
    std::string* error)
{
    if (fingerprint_id.empty()) {
        if (error != nullptr) {
            *error = "fingerprint id is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    // Upsert on (fingerprint_id, name): one row per signal name, latest value
    // wins (Task 06.0 defect 3 — matches the SQL adapter).
    std::vector<FingerprintSignal>& rows = m_signals_[fingerprint_id];
    for (FingerprintSignal& existing : rows) {
        if (existing.name == signal.name) {
            existing.value = signal.value;
            return true;
        }
    }
    rows.push_back(signal);
    return true;
}

bool InMemoryFingerprintRepository::RecordRegeneration(
    const std::string& /*visitor_profile_id*/,
    const std::string& fingerprint_id,
    long long occurred_at,
    std::string* /*error*/)
{
    std::scoped_lock lock(m_mutex_);
    RelatedRegeneration r;
    r.occurred_at = occurred_at;
    m_regenerations_[fingerprint_id].push_back(r);
    return true;
}

bool InMemoryFingerprintRepository::GetByFingerprintHash(
    const std::string& fingerprint_hash,
    FingerprintRecord* out,
    bool* found,
    std::string* error)
{
    if (out == nullptr || found == nullptr) {
        return false;
    }
    if (fingerprint_hash.empty()) {
        if (error != nullptr) {
            *error = "fingerprint_hash is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (const FingerprintRecord& row : m_fingerprints_) {
        if (row.fingerprint_hash == fingerprint_hash) {
            // Write-path lookup: return the row verbatim (join keys included)
            // so the worker reuses the stable surrogate id and counters.
            *out = row;
            *found = true;
            return true;
        }
    }
    *found = false;
    return true;
}

bool InMemoryFingerprintRepository::FindVisitorIdByVisitorHash(
    const std::string& visitor_id_hash,
    std::string* out_visitor_id,
    bool* found,
    std::string* error)
{
    if (out_visitor_id == nullptr || found == nullptr) {
        return false;
    }
    if (visitor_id_hash.empty()) {
        if (error != nullptr) {
            *error = "visitor_id_hash is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    for (const FingerprintRecord& row : m_fingerprints_) {
        if (row.visitor_id_hash == visitor_id_hash) {
            *out_visitor_id = row.visitor_profile_id;
            *found = true;
            return true;
        }
    }
    out_visitor_id->clear();
    *found = false;
    return true;
}

}  // namespace storage
}  // namespace url_shortener
