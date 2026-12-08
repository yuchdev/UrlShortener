#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "url_shortener/storage/i_admin_analytics_repository.hpp"

namespace url_shortener
{
namespace storage
{

/**
 * @brief One stored `tracking_event` row (ADR 0004 §12).
 *
 * Hash-only: the row references the visitor/fingerprint/ip by their opaque
 * surrogate ids, never by a hash or raw value. Written **only** by Task 06.0's
 * public tracking handler; never on the redirect fast path.
 */
struct TrackingEventRecord
{
    ///< Opaque surrogate id (lowercase 32-hex). Minted by the writer.
    std::string id;

    ///< The slug the event was recorded against.
    std::string slug;

    ///< The link id the event was recorded against (optional; may be empty).
    std::string link_id;

    ///< Surrogate id of the associated visitor profile (may be empty).
    std::string visitor_profile_id;

    ///< Surrogate id of the associated fingerprint (may be empty).
    std::string fingerprint_id;

    ///< Surrogate id of the associated IP (may be empty).
    std::string ip_id;

    ///< Coarse risk score `0..100`.
    std::uint32_t risk_score = 0;

    ///< Coarse risk level (`low`/`medium`/`high`/`critical`).
    std::string risk_level = "low";

    ///< The bounded, origin-only referrer stored for the event.
    std::string referrer_bounded;

    ///< Event time, UTC epoch seconds.
    long long occurred_at = 0;
};

/**
 * @brief Storage port for the `tracking_event` join: Task 06.0's write path and
 * the identity/analytics read probes it backs (ADR 0004 §12).
 *
 * This subtask (05.0) owns the schema and the port; Task 06.0's tracking
 * handler is the only writer. The reads back the **real** `analytics.overview`
 * `tracking.available` existence probe and the `analytics.links` per-slug
 * distinct counts (replacing their zero-state placeholders), so an empty table
 * reads as "not available"/zero and a populated one reads the real counts.
 *
 * Hash-only; `bool` + `*error`; an empty/pre-06.0 table is a zero-state
 * success, never a failure. In-memory + SQL adapters implement it and pass a
 * shared contract suite. The SQL adapter binds every value and uses
 * fixed-literal `GROUP BY`/`ORDER BY` (T-170/T-172).
 */
class ITrackingEventRepository
{
public:
    /**
     * @brief Virtual destructor; implementations may be destroyed through a
     * base pointer.
     */
    virtual ~ITrackingEventRepository() = default;

    /**
     * @brief Inserts one tracking event (Task 06.0's writer).
     * @param record The row to insert; its surrogate @ref
     * TrackingEventRecord::id must be a valid identity id.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure or invalid id.
     */
    virtual bool Insert(const TrackingEventRecord& record,
                        std::string* error) = 0;

    /**
     * @brief Whether at least one tracking event exists (the cheap indexed
     * `EXISTS` probe backing `tracking.available`; T-173).
     *
     * Never a `COUNT(*)` and never a full scan — a single-row existence probe.
     * @param[out] out Receives `true` when any row exists, `false` when the
     * table is empty; must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success (including the empty zero-state → `false`);
     * `false` only on a backend failure or when @p out is null.
     */
    virtual bool HasAny(bool* out, std::string* error) = 0;

    /**
     * @brief Exact-count distinct identity/risk figures grouped by slug and
     * **scoped to @p range**, for a whole list page in **one** call (backs
     * `analytics.links`; T-172).
     *
     * Binds exactly N placeholders (N = @p slugs size) plus the two range
     * bounds, built from the bound count and never from slug text; counts are
     * exact (no small-cohort suppression — owner ruling). A slug with no events
     * in the range maps to an all-zero entry. Only `occurred_at` is matched
     * against the range
     * (`from_epoch_seconds <= occurred_at < to_epoch_seconds`); the range's
     * `slug`/`link_id` scope is ignored (the grouping is keyed by @p slugs).
     * @param range The half-open time window to count within (Task 06.0 defect:
     * the figures previously ignored the requested range).
     * @param slugs The page's slugs; may be empty (then @p out is cleared and
     * the call succeeds).
     * @param[out] out Receives one @ref SlugIdentityCounts per requested slug;
     * cleared then filled. Must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success (including the zero-state); `false` only on a
     * backend failure or when @p out is null.
     */
    virtual bool PerSlugCounts(const AnalyticsRange& range,
                               const std::vector<std::string>& slugs,
                               std::map<std::string, SlugIdentityCounts>* out,
                               std::string* error) = 0;

    /**
     * @brief Whether the visitor @p visitor_profile_id already has a stored
     * event referencing @p fingerprint_id (a bounded existence probe; Task
     * 06.0).
     *
     * Backs the per-visitor distinct-fingerprint counter: an event is the
     * visitor's first sighting of a fingerprint exactly when this returns
     * `false` at counter time (the current event is inserted only after the
     * counters are bumped), so `known_fingerprint_count` means "distinct
     * fingerprints this visitor has been seen with" and matches the visitor's
     * related-fingerprints total. A single-row `LIMIT 1` probe over the
     * `(visitor_profile_id, occurred_at)` index — never a full scan.
     * @param visitor_profile_id The visitor's surrogate id; empty is rejected.
     * @param fingerprint_id The fingerprint's surrogate id; empty is rejected.
     * @param[out] out Receives `true` when such an event exists; must be
     * non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on a successful probe; `false` only on a backend failure,
     * an empty id, or a null @p out.
     */
    virtual bool HasVisitorFingerprintEvent(
        const std::string& visitor_profile_id,
        const std::string& fingerprint_id,
        bool* out,
        std::string* error) = 0;

    /**
     * @brief Whether the visitor @p visitor_profile_id already has a stored
     * event from the network @p ip_id (a bounded existence probe; Task 06.0).
     *
     * Backs the per-visitor distinct-network counter: `known_ip_count` means
     * "distinct networks this visitor has been seen from", not "networks new to
     * the whole table" (the Task 06.0 defect — only the first visitor ever seen
     * from a network counted it). A single-row `LIMIT 1` probe over the
     * `(visitor_profile_id, occurred_at)` index — never a full scan.
     * @param visitor_profile_id The visitor's surrogate id; empty is rejected.
     * @param ip_id The network's surrogate id; empty is rejected.
     * @param[out] out Receives `true` when such an event exists; must be
     * non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on a successful probe; `false` only on a backend failure,
     * an empty id, or a null @p out.
     */
    virtual bool HasVisitorIpEvent(const std::string& visitor_profile_id,
                                   const std::string& ip_id,
                                   bool* out,
                                   std::string* error) = 0;
};

}  // namespace storage
}  // namespace url_shortener
