#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "url_shortener/storage/i_admin_analytics_repository.hpp"

namespace url_shortener
{
namespace storage
{
namespace sql
{

class SqlTrackingEventRepository;

/**
 * @brief SQL @ref IAdminAnalyticsRepository backed by the identity/tracking
 * tables (ADR 0004 §12).
 *
 * **Zero-state in this task (03.0).** The identity and `tracking_event` tables
 * are created by migration `007_admin_identity` in Tasks 05.0/06.0, which run in
 * parallel with 03.0. Until they exist this adapter must not query them, so
 * every read returns the documented **zero-state** (all counts `0`, an empty
 * series) and `true` — never an error, exactly as an empty database would. This
 * keeps `analytics.overview` correct (it sums the real `click_events` +
 * link-count totals and overlays these currently-zero identity/risk totals)
 * without a hard-coded non-zero constant and without touching a non-existent
 * table.
 *
 * Tasks 05.0/06.0 **extend** this adapter in place: once `007_admin_identity`
 * lands, the read bodies become real joins (`GROUP BY`/`ORDER BY`/bucket
 * expressions are fixed literals chosen by enum, every value bound, both
 * dialects via @ref is_postgres_). The stored DSN/dialect are recorded here for
 * that extension. No DB session is opened now, so this adapter adds no second
 * handle on any database and cannot fail on an empty/pre-05.0 schema.
 *
 * Thread-safety: the adapter holds only immutable configuration after
 * construction, so all reads are safe to call concurrently.
 */
class SqlAdminAnalyticsRepository final : public IAdminAnalyticsRepository
{
public:
    /**
     * @brief Records the DSN and its dialect for the later (05.0/06.0) real-join
     * extension; opens no session.
     * @param dsn The storage DSN (SQLite path or PostgreSQL connection string).
     * Retained only to select the dialect and, in a later task, to open a
     * session; its value is never logged.
     */
    explicit SqlAdminAnalyticsRepository(const std::string& dsn);

    /**
     * @brief Out-of-line destructor (the owned @ref m_tracking_ is a
     * forward-declared type).
     */
    ~SqlAdminAnalyticsRepository();

    /**
     * @brief Returns the zero-state identity counts (see the class note).
     * @param range Ignored until `007_admin_identity` exists.
     * @param[out] out Receives all-zero counts; must be non-null.
     * @param[out] error Unused; never written (the zero-state never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool distinctIdentityCounts(const AnalyticsRange& range,
                                IdentityCounts* out,
                                std::string* error) override;

    /**
     * @brief Returns the zero-state risk counts (see the class note).
     * @param range Ignored until `007_admin_identity` exists.
     * @param[out] out Receives all-zero counts; must be non-null.
     * @param[out] error Unused; never written (the zero-state never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool riskCounts(const AnalyticsRange& range,
                    RiskCounts* out,
                    std::string* error) override;

    /**
     * @brief Returns the zero-state (empty) suspicious series (see class note).
     * @param range Ignored until `007_admin_identity` exists.
     * @param bucket Ignored until `007_admin_identity` exists.
     * @param[out] out Cleared to an empty series; must be non-null.
     * @param[out] error Unused; never written (the zero-state never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool suspiciousSeries(const AnalyticsRange& range,
                          AnalyticsBucket bucket,
                          std::vector<AnalyticsSeriesPoint>* out,
                          std::string* error) override;

    /**
     * @brief Reports tracking as **unavailable** until the identity/tracking
     * tables exist (see the class note).
     *
     * Returns `false` through @p out (never an error) because migration
     * `007_admin_identity` has not landed in this task; Tasks 05.0/06.0 replace
     * this body with a real check (e.g. the presence of `tracking_event` plus a
     * populated-rows probe) so the frontend's `tracking.available` flag flips on
     * only once the pipeline actually writes identity data.
     * @param[out] out Receives `false`; must be non-null.
     * @param[out] error Unused; never written (the zero-state never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool isTrackingAvailable(bool* out, std::string* error) override;

    /**
     * @brief Returns the zero-state per-slug counts (see the class note).
     *
     * Each requested slug maps to an all-zero @ref SlugIdentityCounts. Tasks
     * 05.0/06.0 replace this body with a single bound-parameter `IN`/`GROUP BY`
     * join over `tracking_event`/`visitor_profile`/`fingerprint`/`ip_address`
     * restricted to @p slugs — never string-built SQL.
     * @param range Ignored until `007_admin_identity` exists.
     * @param slugs The page's slugs; each gets an all-zero entry.
     * @param[out] out Cleared, then filled with one all-zero entry per slug;
     * must be non-null.
     * @param[out] error Unused; never written (the zero-state never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool perSlugCounts(const AnalyticsRange& range,
                       const std::vector<std::string>& slugs,
                       std::map<std::string, SlugIdentityCounts>* out,
                       std::string* error) override;

    /**
     * @brief Returns the zero-state (empty) visitor page (see the class note).
     * @param range Ignored until `007_admin_identity` exists.
     * @param offset Ignored (empty page).
     * @param limit Ignored (empty page).
     * @param[out] out Cleared to an empty page; must be non-null.
     * @param[out] error Unused; never written (the zero-state never fails).
     * @return `true`, or `false` when @p out is null.
     */
    bool linkVisitors(const AnalyticsRange& range,
                      std::size_t offset,
                      std::size_t limit,
                      VisitorPage* out,
                      std::string* error) override;

private:
    ///< `true` when @ref m_dsn_ addresses a PostgreSQL backend; `false` for
    ///< SQLite. **Reserved for Tasks 05.0/06.0**: it selects which dialect the
    ///< real identity-join read (bound-parameter `SELECT`/`GROUP BY` over
    ///< `tracking_event`/`visitor_profile`/`fingerprint`/`ip_address`) binds
    ///< against once migration `007_admin_identity` lands; unused by the current
    ///< zero-state read bodies. Chosen once at construction.
    bool m_is_postgres_ = false;

    ///< The storage DSN. Retained for diagnostics and the Task 06.0 identity
    ///< joins (visitor/fingerprint/ip summary reads are still zero-state here);
    ///< never logged.
    std::string m_dsn_;

    ///< The owned tracking-event repository backing the **real**
    ///< @ref isTrackingAvailable existence probe and @ref perSlugCounts distinct
    ///< counts (Task 05.0 ruling: both are real, not placeholders). A backend
    ///< failure (e.g. the identity schema not yet created in a bare unit test) is
    ///< degraded to the documented zero-state, so an empty/absent table reads as
    ///< "not available"/zero rather than an error.
    std::unique_ptr<SqlTrackingEventRepository> m_tracking_;
};

}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
