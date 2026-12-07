#include "url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp"

#include <algorithm>
#include <mutex>
#include <utility>

namespace url_shortener
{
namespace storage
{

void InMemoryAdminAnalyticsRepository::setIdentityCounts(IdentityCounts counts)
{
    std::scoped_lock lock(m_mutex_);
    m_identity_ = counts;
}

void InMemoryAdminAnalyticsRepository::setRiskCounts(RiskCounts counts)
{
    std::scoped_lock lock(m_mutex_);
    m_risk_ = counts;
}

void InMemoryAdminAnalyticsRepository::setSuspiciousSeries(
    std::vector<AnalyticsSeriesPoint> series)
{
    std::scoped_lock lock(m_mutex_);
    m_suspicious_ = std::move(series);
}

void InMemoryAdminAnalyticsRepository::setTrackingAvailable(bool available)
{
    std::scoped_lock lock(m_mutex_);
    m_tracking_available_ = available;
}

bool InMemoryAdminAnalyticsRepository::distinctIdentityCounts(
    const AnalyticsRange& range, IdentityCounts* out, std::string* /*error*/)
{
    (void)range;
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    *out = m_identity_;
    return true;
}

bool InMemoryAdminAnalyticsRepository::riskCounts(const AnalyticsRange& range,
                                                  RiskCounts* out,
                                                  std::string* /*error*/)
{
    (void)range;
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    *out = m_risk_;
    return true;
}

bool InMemoryAdminAnalyticsRepository::suspiciousSeries(
    const AnalyticsRange& range,
    AnalyticsBucket bucket,
    std::vector<AnalyticsSeriesPoint>* out,
    std::string* /*error*/)
{
    (void)range;
    (void)bucket;
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    *out = m_suspicious_;
    return true;
}

bool InMemoryAdminAnalyticsRepository::isTrackingAvailable(bool* out,
                                                           std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    *out = m_tracking_available_;
    return true;
}

void InMemoryAdminAnalyticsRepository::setSlugCounts(
    std::map<std::string, SlugIdentityCounts> counts)
{
    std::scoped_lock lock(m_mutex_);
    m_slug_counts_ = std::move(counts);
}

void InMemoryAdminAnalyticsRepository::setVisitors(
    std::vector<VisitorSummary> visitors)
{
    std::scoped_lock lock(m_mutex_);
    m_visitors_ = std::move(visitors);
}

bool InMemoryAdminAnalyticsRepository::perSlugCounts(
    const AnalyticsRange& range,
    const std::vector<std::string>& slugs,
    std::map<std::string, SlugIdentityCounts>* out,
    std::string* /*error*/)
{
    (void)range;
    if (out == nullptr) {
        return false;
    }
    std::scoped_lock lock(m_mutex_);
    out->clear();
    for (const std::string& slug : slugs) {
        const auto it = m_slug_counts_.find(slug);
        (*out)[slug] =
            it == m_slug_counts_.end() ? SlugIdentityCounts {} : it->second;
    }
    return true;
}

bool InMemoryAdminAnalyticsRepository::linkVisitors(const AnalyticsRange& range,
                                                    std::size_t offset,
                                                    std::size_t limit,
                                                    VisitorPage* out,
                                                    std::string* /*error*/)
{
    (void)range;
    if (out == nullptr) {
        return false;
    }
    // Internal upper clamp to the same maximum the ArgSpec enforces
    // (analytics.link_visitors `limit.max = 500`). Defense in depth
    // (close-review L2): this backend is safe even if ever called without the
    // registry's ArgSpec gate, mirroring the SQL adapter's clamp.
    constexpr std::size_t k_max_link_visitors_limit = 500;
    // 0 keeps the page default of 50, exactly as the SQL adapter does.
    const std::size_t effective_limit =
        (limit == 0)
            ? std::size_t {50}
            : std::min<std::size_t>(limit, k_max_link_visitors_limit);
    std::scoped_lock lock(m_mutex_);
    out->items.clear();
    out->total = static_cast<std::uint64_t>(m_visitors_.size());
    for (std::size_t i = offset; i < m_visitors_.size()
                                 && out->items.size() < effective_limit;
         ++i)
    {
        out->items.push_back(m_visitors_[i]);
    }
    return true;
}

}  // namespace storage
}  // namespace url_shortener
