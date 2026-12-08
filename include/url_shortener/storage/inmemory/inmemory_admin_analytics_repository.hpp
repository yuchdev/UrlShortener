#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "url_shortener/storage/i_admin_analytics_repository.hpp"

namespace url_shortener
{
namespace storage
{

/**
 * @brief Fixture-driven in-memory @ref IAdminAnalyticsRepository (ADR 0004
 * §12).
 *
 * Holds a single @ref IdentityCounts, @ref RiskCounts, and suspicious series
 * that each read returns verbatim, so tests can feed the counts the identity
 * tables will one day produce without standing up a database. A
 * default-constructed instance returns the **zero-state** (all counts `0`, an
 * empty series), matching the SQL adapter's pre-05.0 behaviour so the shared
 * contract suite can assert both. The injected fixtures are returned
 * irrespective of the query's range/scope/bucket (a test fixture, not a real
 * filter).
 *
 * Thread-safety: every method and setter takes `m_mutex_` exclusively, so the
 * adapter is safe to share across threads (the admin command runtime may read
 * it while a test mutates it).
 */
class InMemoryAdminAnalyticsRepository final : public IAdminAnalyticsRepository
{
public:
    /**
     * @brief Sets the identity counts every @ref distinctIdentityCounts call
     * returns.
     * @param counts The fixture counts to return.
     */
    void setIdentityCounts(IdentityCounts counts);

    /**
     * @brief Sets the risk counts every @ref riskCounts call returns.
     * @param counts The fixture counts to return.
     */
    void setRiskCounts(RiskCounts counts);

    /**
     * @brief Sets the suspicious series every @ref suspiciousSeries call
     * returns.
     * @param series The fixture series to return (copied).
     */
    void setSuspiciousSeries(std::vector<AnalyticsSeriesPoint> series);

    /**
     * @brief Sets the tracking-availability flag every @ref isTrackingAvailable
     * call returns, so a test can flip it between the pre-05.0 default and the
     * populated state.
     * @param available The fixture availability flag to return.
     */
    void setTrackingAvailable(bool available);

    /**
     * @brief Returns the fixture identity counts.
     * @param range Ignored (a fixture, not a filter).
     * @param[out] out Receives the fixture counts; must be non-null.
     * @param[out] error Unused; never written (this adapter never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool distinctIdentityCounts(const AnalyticsRange& range,
                                IdentityCounts* out,
                                std::string* error) override;

    /**
     * @brief Returns the fixture risk counts.
     * @param range Ignored (a fixture, not a filter).
     * @param[out] out Receives the fixture counts; must be non-null.
     * @param[out] error Unused; never written (this adapter never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool riskCounts(const AnalyticsRange& range,
                    RiskCounts* out,
                    std::string* error) override;

    /**
     * @brief Returns the fixture suspicious series.
     * @param range Ignored (a fixture, not a filter).
     * @param bucket Ignored (a fixture, not a filter).
     * @param[out] out Cleared, then filled with the fixture series; must be
     * non-null.
     * @param[out] error Unused; never written (this adapter never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool suspiciousSeries(const AnalyticsRange& range,
                          AnalyticsBucket bucket,
                          std::vector<AnalyticsSeriesPoint>* out,
                          std::string* error) override;

    /**
     * @brief Returns the fixture tracking-availability flag.
     * @param[out] out Receives the fixture flag; must be non-null.
     * @param[out] error Unused; never written (this adapter never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool isTrackingAvailable(bool* out, std::string* error) override;

    /**
     * @brief Sets the per-slug counts every @ref perSlugCounts call draws from.
     * @param counts Map keyed by slug; a requested slug absent from the map
     * reads the all-zero state.
     */
    void setSlugCounts(std::map<std::string, SlugIdentityCounts> counts);

    /**
     * @brief Sets the visitor summaries every @ref linkVisitors call pages.
     * @param visitors The fixture masked visitor rows; copied.
     */
    void setVisitors(std::vector<VisitorSummary> visitors);

    /**
     * @brief Returns the fixture per-slug counts for @p slugs (missing slug ->
     * all-zero entry).
     * @param range Ignored (a fixture, not a filter).
     * @param slugs The slugs to return counts for.
     * @param[out] out Cleared, then filled with one entry per requested slug;
     * must be non-null.
     * @param[out] error Unused; never written (this adapter never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool perSlugCounts(const AnalyticsRange& range,
                       const std::vector<std::string>& slugs,
                       std::map<std::string, SlugIdentityCounts>* out,
                       std::string* error) override;

    /**
     * @brief Returns the paged fixture visitor summaries.
     * @param range Ignored (a fixture, not a filter).
     * @param offset Leading rows to skip.
     * @param limit Maximum rows to return.
     * @param[out] out Cleared, then filled; must be non-null.
     * @param[out] error Unused; never written (this adapter never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool linkVisitors(const AnalyticsRange& range,
                      std::size_t offset,
                      std::size_t limit,
                      VisitorPage* out,
                      std::string* error) override;

private:
    ///< The identity counts every read returns; guarded by @ref m_mutex_.
    IdentityCounts m_identity_;

    ///< The risk counts every read returns; guarded by @ref m_mutex_.
    RiskCounts m_risk_;

    ///< The suspicious series every read returns; guarded by @ref m_mutex_.
    std::vector<AnalyticsSeriesPoint> m_suspicious_;

    ///< The tracking-availability flag every @ref isTrackingAvailable call
    ///< returns; `false` (pre-05.0 default) until a test flips it. Guarded by
    ///< @ref m_mutex_.
    bool m_tracking_available_ = false;

    ///< The per-slug counts @ref perSlugCounts draws from; guarded by
    ///< @ref m_mutex_.
    std::map<std::string, SlugIdentityCounts> m_slug_counts_;

    ///< The masked visitor summaries @ref linkVisitors pages; guarded by
    ///< @ref m_mutex_.
    std::vector<VisitorSummary> m_visitors_;

    ///< Guards every field on all public calls.
    std::mutex m_mutex_;
};

}  // namespace storage
}  // namespace url_shortener
