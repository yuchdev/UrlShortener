#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace url_shortener
{
namespace storage
{

/**
 * @brief The half-open UTC window (and optional link scope) one admin-analytics
 * read is computed over.
 *
 * Mirrors the `click_events` aggregate convention: events are matched when
 * `from_epoch_seconds <= occurred_at < to_epoch_seconds` (half-open, so the
 * caller converts an inclusive wire `to` to an exclusive bound by adding one
 * second before calling). Times are UTC epoch seconds; bucketing stays UTC in
 * this milestone (ADR 0004 §12, plan C3).
 */
struct AnalyticsRange
{
    ///< Inclusive window start, UTC epoch seconds.
    long long from_epoch_seconds = 0;

    ///< Exclusive window end, UTC epoch seconds.
    long long to_epoch_seconds = 0;

    ///< Restrict to this slug; empty means no slug scope.
    std::string slug;

    ///< Restrict to this link id; empty means no link-id scope.
    std::string link_id;
};

/**
 * @brief Time-bucket granularity for an identity/risk series.
 *
 * The same three-value granularity as `analytics::AggregateBucket`
 * (`minute` is dropped, ADR 0004 §5/§12); declared independently so this
 * storage port carries no dependency on the hot-path analytics headers.
 */
enum class AnalyticsBucket
{
    ///< One-hour buckets.
    hour,

    ///< One-day buckets.
    day,

    ///< One-week buckets.
    week
};

/**
 * @brief Distinct-identity counts over the `tracking_event`/identity tables for
 * one range (ADR 0004 §12).
 *
 * Every field reads `0` until the public tracking endpoint (Tasks 05.0/06.0)
 * populates `tracking_event`/`visitor_profile`/`fingerprint`/`ip_address`; the
 * SQL adapter in this task returns the zero-state (the tables arrive in
 * migration `007_admin_identity`).
 */
struct IdentityCounts
{
    ///< Distinct `visitor_profile` rows seen in the range.
    std::uint64_t unique_visitor_profiles = 0;

    ///< Distinct `fingerprint` rows seen in the range.
    std::uint64_t unique_fingerprints = 0;

    ///< Distinct `ip_address` rows seen in the range.
    std::uint64_t unique_ips = 0;
};

/**
 * @brief Risk-event counts over `tracking_event.risk_level` /
 * `fingerprint_signal` / `fingerprint_regeneration_event` for one range
 * (ADR 0004 §12).
 *
 * As with @ref IdentityCounts, every field reads `0` until Tasks 05.0/06.0
 * populate the tables; the SQL adapter here returns the zero-state.
 */
struct RiskCounts
{
    ///< Tracking events whose `risk_level` is suspicious.
    std::uint64_t suspicious_events = 0;

    ///< Tracking events classified as bot traffic.
    std::uint64_t bot_events = 0;

    ///< Fingerprint-signal tampering events.
    std::uint64_t tampering_events = 0;

    ///< Fingerprint regeneration attempts.
    std::uint64_t fingerprint_regeneration_attempts = 0;
};

/**
 * @brief Per-slug identity and risk counts for one admin-analytics list page
 * (ADR 0004 §7, Task 04.0/02 requirement 2).
 *
 * Returned, keyed by slug, from @ref IAdminAnalyticsRepository::perSlugCounts
 * so the `analytics.links` enriched list computes every row's distinct-visitor
 * / risk figures in **one** batched call rather than N per-row reads (threat
 * model T-154). Every field reads `0` until the public tracking endpoint (Tasks
 * 05.0/06.0) populates `tracking_event`/identity tables; the SQL adapter
 * returns the zero-state until migration `007_admin_identity` lands.
 */
struct SlugIdentityCounts
{
    ///< Distinct `visitor_profile` rows seen for the slug in the range.
    std::uint64_t unique_visitors = 0;

    ///< Distinct `ip_address` rows seen for the slug in the range.
    std::uint64_t unique_ips = 0;

    ///< Distinct `fingerprint` rows seen for the slug in the range.
    std::uint64_t unique_fingerprints = 0;

    ///< Total identity/tracking events for the slug in the range; the
    ///< denominator of `suspicious_pct`.
    std::uint64_t total_events = 0;

    ///< Tracking events for the slug classified suspicious; the numerator of
    ///< `suspicious_pct`.
    std::uint64_t suspicious_events = 0;
};

/**
 * @brief One masked associated-visitor summary for a link (ADR 0004 §11,
 * amended Task 05.0).
 *
 * Carries **only** the opaque per-visitor **surrogate id** and coarse fields —
 * never a hash (`visitor_id_hash` is a server-side join key, T-168) and never a
 * raw client id or IP. The shape is fixed so the frontend (subtask 03) can bind
 * against it; it stays an empty page until Tasks 05.0/06.0 populate the
 * identity tables. `analytics.link_visitors` is **Admin-only** (a visitor
 * traversal).
 */
struct VisitorSummary
{
    ///< Opaque surrogate visitor id (lowercase 32-hex; never a hash, T-168).
    std::string visitor_id;

    ///< Coarse first-seen time, UTC epoch seconds.
    long long first_seen_at = 0;

    ///< Coarse last-seen time, UTC epoch seconds.
    long long last_seen_at = 0;

    ///< Redirects attributed to this visitor on the link.
    std::uint64_t redirect_count = 0;

    ///< Coarse risk level (`low`/`medium`/`high`/`critical`).
    std::string risk_level;
};

/**
 * @brief One page of the per-link associated-visitor summaries.
 */
struct VisitorPage
{
    ///< The requested window of masked visitor summaries.
    std::vector<VisitorSummary> items;

    ///< Total associated visitors matched before paging.
    std::uint64_t total = 0;
};

/**
 * @brief One point of an identity/risk time series: a bucket start and its
 * count.
 */
struct AnalyticsSeriesPoint
{
    ///< Bucket start, UTC epoch seconds, aligned to the query's
    ///< @ref AnalyticsBucket width.
    long long bucket_start_epoch_seconds = 0;

    ///< Number of matching events in the bucket.
    std::uint64_t count = 0;
};

/**
 * @brief Storage port for the admin-analytics reads that are **not** on the
 * hot-path `analytics::IClickEventRepository` (ADR 0004 §12).
 *
 * Provides the distinct identity counts, risk-event counts, and the
 * suspicious-event series the `analytics.overview` command overlays onto the
 * real `click_events` + link-count totals. The hot-path click repository is
 * **not** modified; this port is read only by the admin runtime, on the admin
 * thread.
 *
 * As with every storage port in this codebase, expected failures are reported
 * via the `bool` + `*error` out-param convention and never by throwing; an
 * empty/pre-05.0 database is a **zero-state success**, never a failure. Two
 * adapters implement it: an in-memory adapter (fixture-driven, used by the
 * service tests) and a SQL adapter (returns the zero-state until migration
 * `007_admin_identity` lands and Tasks 05.0/06.0 fill in the real joins).
 */
class IAdminAnalyticsRepository
{
public:
    /**
     * @brief Virtual destructor; implementations may be destroyed through a
     * base `IAdminAnalyticsRepository*`.
     */
    virtual ~IAdminAnalyticsRepository() = default;

    /**
     * @brief Distinct identity counts for @p range.
     * @param range The window/scope to count over.
     * @param[out] out Receives the counts on success; must be non-null. Left
     * unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a
     * backend-specific failure reason; left untouched on success.
     * @return `true` on success (including a zero-state empty/pre-05.0
     * database); `false` only on a backend failure or when @p out is null.
     */
    virtual bool distinctIdentityCounts(const AnalyticsRange& range,
                                        IdentityCounts* out,
                                        std::string* error) = 0;

    /**
     * @brief Risk-event counts for @p range.
     * @param range The window/scope to count over.
     * @param[out] out Receives the counts on success; must be non-null. Left
     * unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a
     * backend-specific failure reason; left untouched on success.
     * @return `true` on success (including a zero-state empty/pre-05.0
     * database); `false` only on a backend failure or when @p out is null.
     */
    virtual bool riskCounts(const AnalyticsRange& range,
                            RiskCounts* out,
                            std::string* error) = 0;

    /**
     * @brief Suspicious-event time series for @p range at @p bucket.
     * @param range The window/scope to count over.
     * @param bucket The time-bucket granularity.
     * @param[out] out Receives the (possibly empty) series on success; must be
     * non-null. Cleared and refilled on success; left unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a
     * backend-specific failure reason; left untouched on success.
     * @return `true` on success (an empty series is the zero-state, not a
     * failure); `false` only on a backend failure or when @p out is null.
     */
    virtual bool suspiciousSeries(const AnalyticsRange& range,
                                  AnalyticsBucket bucket,
                                  std::vector<AnalyticsSeriesPoint>* out,
                                  std::string* error) = 0;

    /**
     * @brief Whether the identity/tracking pipeline is actually populating the
     * `tracking_event`/identity tables this port reads.
     *
     * Surfaced verbatim as the `analytics.overview` top-level
     * `tracking.available` flag (ADR 0004 §6/§12) so the frontend can
     * distinguish a genuine all-zero identity/risk result from the pre-05.0
     * state where those tables do not yet exist. It is **real state read
     * through the port**, never a constant baked into the serializer: the
     * in-memory adapter returns a settable value (default `false`), and the SQL
     * adapter returns `false` until migration `007_admin_identity` and Tasks
     * 05.0/06.0 wire the real check.
     *
     * The out-param/return split deliberately distinguishes a genuine
     * `available == false` (return `true`, @p out set to `false`) from a
     * backend failure (return `false`), so the service can report
     * `available:false` without conflating the two. A backend failure on this
     * read must not fail the whole overview: the service treats `false` here as
     * "unavailable" and logs once (ADR 0004 §12 / Task 03.0 review item 1).
     *
     * @param[out] out Receives the availability flag on success; must be
     * non-null. Left unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a
     * backend-specific failure reason; left untouched on success.
     * @return `true` on success (@p out populated, including a legitimate
     * `false`); `false` only on a backend failure or when @p out is null.
     */
    virtual bool isTrackingAvailable(bool* out, std::string* error) = 0;

    /**
     * @brief Distinct-identity and risk counts for a whole page of slugs in
     * **one** call (Task 04.0/02 requirement 2; threat model T-154).
     *
     * Backs the `analytics.links` enriched list: it is called once per request
     * with the page's slugs, so a row's `unique_visitors`/`unique_ips`/
     * `unique_fingerprints`/`suspicious_pct` figures cost no per-row query and
     * no second whole-store scan. The real join over
     * `tracking_event`/`visitor_profile`/`fingerprint`/`ip_address` restricted
     * to
     * @p slugs (a bound-parameter `IN`/`GROUP BY`) is filled in by Tasks
     * 05.0/06.0; until then every slug reads the **zero-state**.
     *
     * @param range The window/scope to count over (its `slug`/`link_id` scope
     * is ignored here — the per-slug grouping is keyed by @p slugs).
     * @param slugs The page's slugs to count for; may be empty (then @p out is
     * cleared and the call succeeds).
     * @param[out] out Receives one @ref SlugIdentityCounts per requested slug
     * (a slug with no data maps to an all-zero entry or is simply absent — the
     * caller treats a missing slug as zero); cleared then filled on success.
     * Must be non-null. Left unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a
     * backend-specific failure reason; left untouched on success.
     * @return `true` on success (including the zero-state); `false` only on a
     * backend failure or when @p out is null.
     */
    virtual bool perSlugCounts(const AnalyticsRange& range,
                               const std::vector<std::string>& slugs,
                               std::map<std::string, SlugIdentityCounts>* out,
                               std::string* error) = 0;

    /**
     * @brief Paged masked associated-visitor summaries for the exact slug in
     * @p range (`analytics.link_visitors`; ADR 0004 §11).
     *
     * Returns **only** hash/coarse identifiers. Zero-state (empty page) until
     * Tasks 05.0/06.0 populate the identity tables; `analytics.link_visitors`
     * carries the top-level `tracking.available` flag so a console can tell the
     * empty page apart from "no visitors".
     *
     * @param range The window/scope; @ref AnalyticsRange::slug is the exact
     * slug.
     * @param offset Number of leading visitor rows to skip.
     * @param limit Maximum visitor rows to return (the caller clamps it).
     * @param[out] out Receives the page on success; cleared then filled. Must
     * be non-null. Left unmodified on failure.
     * @param[out] error If non-null and the call fails, receives the reason.
     * @return `true` on success (including the empty zero-state); `false` on a
     * backend failure or when @p out is null.
     */
    virtual bool linkVisitors(const AnalyticsRange& range,
                              std::size_t offset,
                              std::size_t limit,
                              VisitorPage* out,
                              std::string* error) = 0;
};

}  // namespace storage
}  // namespace url_shortener
