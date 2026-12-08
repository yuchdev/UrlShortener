#include <set>

#include "url_shortener/storage/inmemory/in_memory_tracking_event_repository.hpp"

#include "url_shortener/storage/identity_id.hpp"

namespace url_shortener
{
namespace storage
{

bool InMemoryTrackingEventRepository::Insert(const TrackingEventRecord& record,
                                             std::string* error)
{
    if (!record.id.empty() && !isValidIdentityId(record.id)) {
        if (error != nullptr) {
            *error = "tracking event id is not a valid identity id";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    m_events_.push_back(record);
    return true;
}

bool InMemoryTrackingEventRepository::HasAny(bool* out, std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    *out = !m_events_.empty();
    return true;
}

bool InMemoryTrackingEventRepository::PerSlugCounts(
    const AnalyticsRange& range,
    const std::vector<std::string>& slugs,
    std::map<std::string, SlugIdentityCounts>* out,
    std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    out->clear();
    if (slugs.empty()) {
        return true;
    }

    // Per-slug distinct sets + totals, scoped to the half-open range (Task 06.0
    // defect 6: the figures must follow the requested window). `to <= 0` means
    // an unbounded upper edge. Exact counts (no suppression).
    struct Accum
    {
        std::set<std::string> visitors;
        std::set<std::string> ips;
        std::set<std::string> fingerprints;
        std::uint64_t total = 0;
        std::uint64_t suspicious = 0;
    };
    std::map<std::string, Accum> accum;
    std::set<std::string> wanted(slugs.begin(), slugs.end());
    for (const TrackingEventRecord& e : m_events_) {
        if (wanted.find(e.slug) == wanted.end()) {
            continue;
        }
        if (e.occurred_at < range.from_epoch_seconds
            || (range.to_epoch_seconds > 0
                && e.occurred_at >= range.to_epoch_seconds))
        {
            continue;
        }
        Accum& a = accum[e.slug];
        if (!e.visitor_profile_id.empty()) {
            a.visitors.insert(e.visitor_profile_id);
        }
        if (!e.ip_id.empty()) {
            a.ips.insert(e.ip_id);
        }
        if (!e.fingerprint_id.empty()) {
            a.fingerprints.insert(e.fingerprint_id);
        }
        ++a.total;
        if (e.risk_level != "low") {
            ++a.suspicious;
        }
    }

    for (const std::string& slug : slugs) {
        SlugIdentityCounts c;
        const auto it = accum.find(slug);
        if (it != accum.end()) {
            c.unique_visitors =
                static_cast<std::uint64_t>(it->second.visitors.size());
            c.unique_ips = static_cast<std::uint64_t>(it->second.ips.size());
            c.unique_fingerprints =
                static_cast<std::uint64_t>(it->second.fingerprints.size());
            c.total_events = it->second.total;
            c.suspicious_events = it->second.suspicious;
        }
        (*out)[slug] = c;
    }
    return true;
}

bool InMemoryTrackingEventRepository::HasVisitorFingerprintEvent(
    const std::string& visitor_profile_id,
    const std::string& fingerprint_id,
    bool* out,
    std::string* error)
{
    if (out == nullptr) {
        return false;
    }
    if (visitor_profile_id.empty() || fingerprint_id.empty()) {
        if (error != nullptr) {
            *error = "visitor or fingerprint id is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    *out = false;
    for (const TrackingEventRecord& e : m_events_) {
        if (e.visitor_profile_id == visitor_profile_id
            && e.fingerprint_id == fingerprint_id)
        {
            *out = true;
            break;
        }
    }
    return true;
}

bool InMemoryTrackingEventRepository::HasVisitorIpEvent(
    const std::string& visitor_profile_id,
    const std::string& ip_id,
    bool* out,
    std::string* error)
{
    if (out == nullptr) {
        return false;
    }
    if (visitor_profile_id.empty() || ip_id.empty()) {
        if (error != nullptr) {
            *error = "visitor or ip id is empty";
        }
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    *out = false;
    for (const TrackingEventRecord& e : m_events_) {
        if (e.visitor_profile_id == visitor_profile_id && e.ip_id == ip_id) {
            *out = true;
            break;
        }
    }
    return true;
}

std::size_t InMemoryTrackingEventRepository::size() const
{
    std::scoped_lock lock(m_mutex_);
    return m_events_.size();
}

std::vector<TrackingEventRecord> InMemoryTrackingEventRepository::events() const
{
    std::scoped_lock lock(m_mutex_);
    return m_events_;
}

}  // namespace storage
}  // namespace url_shortener
