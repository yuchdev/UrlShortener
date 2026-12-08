#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <soci/soci.h>

#include "url_shortener/storage/i_tracking_event_repository.hpp"

namespace url_shortener
{
namespace storage
{
namespace sql
{

/**
 * @brief SQL @ref ITrackingEventRepository over the `tracking_event` table
 * (ADR 0004 §12, Task 05.0).
 *
 * Opens its own SOCI session (serialized by an internal mutex) and assumes the
 * schema exists (`SqlIdentitySchema::Bootstrap` is the single owner; this
 * adapter does not bootstrap). `HasAny` is a cheap `LIMIT 1` existence probe
 * (never a whole-table `COUNT(*)`). `PerSlugCounts` issues **one** query
 * binding exactly N
 * `:sN` placeholders (N = slug count), built from the bound count and never
 * from slug text (T-172), with fixed-literal `GROUP BY`. Counts are exact (no
 * small-cohort suppression — owner ruling).
 *
 * Thread-safety: the owned session is used only under @ref mutex_.
 */
class SqlTrackingEventRepository final : public ITrackingEventRepository
{
public:
    /**
     * @brief Opens the identity-store session for @p dsn (no schema bootstrap).
     * @param dsn The storage DSN (SQLite path or PostgreSQL connection string);
     * never logged.
     * @throws soci::soci_error when the session cannot be opened.
     */
    explicit SqlTrackingEventRepository(const std::string& dsn,
                                        int busy_timeout_ms = 5000);

    /// @copydoc ITrackingEventRepository::Insert
    bool Insert(const TrackingEventRecord& record, std::string* error) override;

    /// @copydoc ITrackingEventRepository::HasAny
    bool HasAny(bool* out, std::string* error) override;

    /// @copydoc ITrackingEventRepository::PerSlugCounts
    bool PerSlugCounts(const AnalyticsRange& range,
                       const std::vector<std::string>& slugs,
                       std::map<std::string, SlugIdentityCounts>* out,
                       std::string* error) override;

    /// @copydoc ITrackingEventRepository::HasVisitorFingerprintEvent
    bool HasVisitorFingerprintEvent(const std::string& visitor_profile_id,
                                    const std::string& fingerprint_id,
                                    bool* out,
                                    std::string* error) override;

    /// @copydoc ITrackingEventRepository::HasVisitorIpEvent
    bool HasVisitorIpEvent(const std::string& visitor_profile_id,
                           const std::string& ip_id,
                           bool* out,
                           std::string* error) override;

    /**
     * @brief Distinct `visitor_profile`/`fingerprint`/`ip` counts over the
     * `tracking_event` join for @p range (backs `analytics.overview`; Task 06.0
     * defect 4).
     *
     * One grouped query with the two range bounds bound as parameters; distinct
     * counts ignore NULL identity links. Not on @ref ITrackingEventRepository
     * (the admin-analytics adapter owns this concrete object and the in-memory
     * analytics adapter is fixture-driven), so it is a concrete method here.
     * @param range The half-open window (`from <= occurred_at < to`; `to <= 0`
     * is unbounded above). Scoped further by @ref AnalyticsRange::slug when
     * set.
     * @param[out] out Receives the counts; must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure or a null @p out.
     */
    bool DistinctIdentityCounts(const AnalyticsRange& range,
                                IdentityCounts* out,
                                std::string* error);

    /**
     * @brief Risk-event counts over the `tracking_event` join for @p range
     * (backs `analytics.overview`; Task 06.0 defect 4).
     *
     * Definitions (Task 06.0): `suspicious_events` = events with
     * `risk_level <> 'low'`; `bot_events` / `tampering_events` = events whose
     * fingerprint currently carries a stored `bot='1'` / `tampering='1'` signal
     * (an indexed `EXISTS` over `fingerprint_signal`);
     * `fingerprint_regeneration_ attempts` = `fingerprint_regeneration_event`
     * rows in range (by `occurred_at`). All bounded by @p range.
     * @param range The half-open window.
     * @param[out] out Receives the counts; must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure or a null @p out.
     */
    bool RiskCounts(const AnalyticsRange& range,
                    storage::RiskCounts* out,
                    std::string* error);

    /**
     * @brief Suspicious-event (`risk_level <> 'low'`) time series bucketed at
     * @p bucket over @p range (backs `analytics.overview`; Task 06.0 defect 4).
     *
     * Buckets are UTC epoch-aligned (floor division by the bucket width); only
     * non-empty buckets are returned, ordered by bucket start.
     * @param range The half-open window.
     * @param bucket The bucket granularity.
     * @param[out] out Receives the (possibly empty) series; cleared then
     * filled. Must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure or a null @p out.
     */
    bool SuspiciousSeries(const AnalyticsRange& range,
                          AnalyticsBucket bucket,
                          std::vector<AnalyticsSeriesPoint>* out,
                          std::string* error);

    /**
     * @brief Paged masked associated-visitor summaries for the exact
     * @ref AnalyticsRange::slug (backs `analytics.link_visitors`; Task 06.0
     * defect 5).
     *
     * Returns one row per distinct visitor seen on the slug, with per-link
     * aggregates (first/last sighting on the link, redirect count on the link)
     * and the visitor's current risk level; ordered by last sighting
     * descending. Only the opaque surrogate `visitor_id` — never a hash
     * (T-168). Time-bounded by
     * @p range when `to_epoch_seconds > 0`, else all-time for the slug.
     * @param range The slug scope (and optional window).
     * @param offset Visitor rows to skip.
     * @param limit Maximum visitor rows to return.
     * @param[out] out Receives the page; cleared then filled. Must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success (including an empty page); `false` on a backend
     * failure or a null @p out.
     */
    bool LinkVisitors(const AnalyticsRange& range,
                      std::size_t offset,
                      std::size_t limit,
                      VisitorPage* out,
                      std::string* error);

private:
    ///< `true` when @ref session_ addresses PostgreSQL; `false` for SQLite.
    bool is_postgres_ = false;

    ///< Serializes every operation on the owned session.
    std::mutex mutex_;

    ///< The owned identity-store session.
    soci::session session_;
};

}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
