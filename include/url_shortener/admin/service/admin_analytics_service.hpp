#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "url_shortener/analytics/aggregate_query.hpp"
#include "url_shortener/analytics/aggregate_stats.hpp"
#include "url_shortener/core/clock.hpp"

namespace url_shortener
{
namespace analytics
{
class IClickEventRepository;
}
namespace app
{
class ILinkLister;
class LinkCommandService;
}  // namespace app
namespace storage
{
class IAdminAnalyticsRepository;
}

namespace admin
{

/**
 * @brief The resolved query for one `analytics.overview` computation.
 *
 * `from`/`to` are **inclusive** UTC epoch seconds as they arrive on the wire
 * (plan C3); the service converts the inclusive `to` to the half-open
 * `click_events` bound internally. When either is absent the service applies
 * the default range (the last 24 hours ending at the injected clock's `now`).
 */
struct AnalyticsOverviewQuery
{
    ///< Inclusive window start, UTC epoch seconds; unset applies the default.
    std::optional<long long> from;

    ///< Inclusive window end, UTC epoch seconds; unset applies the default.
    std::optional<long long> to;

    ///< Time-bucket granularity for the series; defaults to `day`.
    analytics::AggregateBucket bucket = analytics::AggregateBucket::day;

    ///< Restrict to this slug; empty means no slug scope.
    std::string slug;

    ///< Restrict to this link id; empty means no link-id scope.
    std::string link_id;
};

/**
 * @brief One point of an `analytics.overview` time series.
 */
struct AnalyticsOverviewSeriesPoint
{
    ///< Bucket start, UTC epoch seconds, aligned to the query bucket width.
    long long bucket_start = 0;

    ///< Number of matching events in the bucket.
    std::uint64_t count = 0;
};

/**
 * @brief The fully-resolved `analytics.overview` result (ADR 0004 §6/§12).
 *
 * Every field is structurally present so the frontend contract is stable. The
 * **real** fields (computed from `click_events` + the link count) are
 * @ref redirects, @ref successful_redirects, @ref failed_redirects,
 * @ref active_url_pairs, and @ref series_redirects. The remaining totals and
 * @ref series_suspicious are **`0`/empty until Tasks 05.0/06.0** populate the
 * identity/`tracking_event` tables; they are overlaid from
 * `storage::IAdminAnalyticsRepository` (whose SQL adapter returns the
 * zero-state now), never a hard-coded constant.
 */
struct AnalyticsOverviewResult
{
    ///< Inclusive window start echoed back, UTC epoch seconds.
    long long range_from = 0;

    ///< Inclusive window end echoed back, UTC epoch seconds.
    long long range_to = 0;

    ///< Bucket granularity echoed back (`hour`/`day`/`week`).
    std::string bucket;

    ///< Total redirect attempts in the range (real; `click_events`).
    std::uint64_t redirects = 0;

    ///< Attempts with a 3xx status (real; `click_events`).
    std::uint64_t successful_redirects = 0;

    ///< `redirects - successful_redirects` (real; `click_events`).
    std::uint64_t failed_redirects = 0;

    ///< Active link count (real; `link.list status=active total`).
    std::uint64_t active_url_pairs = 0;

    ///< Distinct visitor profiles (zero until 05.0/06.0).
    std::uint64_t unique_visitor_profiles = 0;

    ///< Distinct fingerprints (zero until 05.0/06.0).
    std::uint64_t unique_fingerprints = 0;

    ///< Distinct IPs (zero until 05.0/06.0).
    std::uint64_t unique_ips = 0;

    ///< Suspicious tracking events (zero until 05.0/06.0).
    std::uint64_t suspicious_events = 0;

    ///< Bot tracking events (zero until 05.0/06.0).
    std::uint64_t bot_events = 0;

    ///< Tampering events (zero until 05.0/06.0).
    std::uint64_t tampering_events = 0;

    ///< Fingerprint regeneration attempts (zero until 05.0/06.0).
    std::uint64_t fingerprint_regeneration_attempts = 0;

    ///< Zero-filled redirect series, ascending by `bucket_start` (real).
    std::vector<AnalyticsOverviewSeriesPoint> series_redirects;

    ///< Suspicious series, ascending by `bucket_start`; empty until 05.0/06.0.
    std::vector<AnalyticsOverviewSeriesPoint> series_suspicious;

    ///< Whether the identity/tracking pipeline is actually populating the
    ///< tables the identity/risk totals and suspicious series read from
    ///< (`storage::IAdminAnalyticsRepository::isTrackingAvailable`). Serialized
    ///< as the top-level `tracking.available` flag so the frontend can tell a
    ///< genuine all-zero identity result from the pre-05.0 "tables do not exist
    ///< yet" state. `false` in this task (the SQL adapter reports unavailable);
    ///< a repository failure reading it is reported as `false`, not an overview
    ///< error (ADR 0004 §6/§12).
    bool tracking_available = false;
};

/**
 * @brief Outcome category of @ref AdminAnalyticsService::overview.
 *
 * Lets the command handler map a service failure onto the right command error
 * code without the service depending on the command layer.
 */
enum class AnalyticsOverviewStatus
{
    ///< The overview was computed; the result out-param is populated.
    ok,

    ///< The resolved range was rejected (only one of `from`/`to` supplied,
    ///< `from` after `to`, or a span over 366 days); maps to `invalid_field`.
    invalid_range,

    ///< A backing repository failed; maps to `storage_failure`.
    repository_error
};

/**
 * @brief Outcome category of the per-link analytics reads (Task 04.0/02).
 *
 * Lets a command handler map a service outcome onto the right command error
 * code without the service depending on the command layer.
 */
enum class AdminLinkReadStatus
{
    ///< The read succeeded; the result JSON out-param is populated.
    ok,

    ///< The resolved range was rejected (only one of `from`/`to`, `from` after
    ///< `to`, an epoch over the cap, or a span over 366 days); maps to
    ///< `invalid_field`.
    invalid_range,

    ///< No link exists for the requested slug; maps to `not_found`. Every
    ///< per-link read (`analytics.link` and its sub-resources) is consistent:
    ///< all return `not_found` for a well-formed but unknown slug.
    not_found,

    ///< A backing repository failed; maps to `storage_failure`.
    repository_error
};

/**
 * @brief The resolved query for one per-link range read (`analytics.link`,
 * `.link_timeseries`, `.link_referrers`).
 *
 * `from`/`to` are inclusive UTC epoch seconds as they arrive on the wire; when
 * both are absent the service applies the default range (the last 24 hours
 * ending at the injected clock's `now`), exactly like the overview.
 */
struct AdminLinkRangeQuery
{
    ///< The exact slug the read is scoped to (already `isValidSlug`-validated).
    std::string slug;

    ///< Inclusive window start, UTC epoch seconds; unset applies the default.
    std::optional<long long> from;

    ///< Inclusive window end, UTC epoch seconds; unset applies the default.
    std::optional<long long> to;
};

/**
 * @brief The resolved query for `analytics.links` (the enriched URL-pair list).
 *
 * Mirrors `link.list`'s filters (the link fields come from one lister pass)
 * plus the identity-figure range. Redirect/last-redirect are **lifetime**
 * counts from the lister's per-item stats; `from`/`to` scope only the
 * identity/risk figures (zero until Tasks 05.0/06.0), not the redirect counts.
 */
struct AdminLinksListQuery
{
    ///< Identity-figure window start, UTC epoch seconds; unset = all-time.
    std::optional<long long> from;

    ///< Identity-figure window end, UTC epoch seconds; unset = all-time.
    std::optional<long long> to;

    ///< Lifecycle status token (`all`/`active`/`disabled`/`expired`/`deleted`);
    ///< empty applies the `active` default.
    std::string status;

    ///< Free-text substring filter (slug/target URL); empty = unset.
    std::string q;

    ///< Exact-match tag filter; empty = unset.
    std::string tag;

    ///< Exact-match campaign filter; empty = unset.
    std::string campaign;

    ///< Sort field token (`created_at`/`slug`/`updated_at`); empty defaults to
    ///< `created_at`.
    std::string sort;

    ///< `true` sorts descending (newest first).
    bool descending = true;

    ///< Zero-based offset after filtering/sorting.
    std::size_t offset = 0;

    ///< Maximum rows to return (1..500).
    std::size_t limit = 50;
};

/**
 * @brief The resolved query for `analytics.link_events` (exact-slug recent
 * redirect events; T-158/T-159/T-160).
 */
struct AdminLinkEventsQuery
{
    ///< The exact slug the events are scoped to (never a substring `q`).
    std::string slug;

    ///< Inclusive window start, UTC epoch seconds; unset applies the default.
    std::optional<long long> from;

    ///< Inclusive window end, UTC epoch seconds; unset applies the default.
    std::optional<long long> to;

    ///< Optional exact HTTP status filter (100..599); unset = no status filter.
    std::optional<int> status_code;

    ///< Zero-based offset into the matched events (newest first).
    std::size_t offset = 0;

    ///< Maximum events to return (clamped to `kMaxClickEventPageSize`).
    std::size_t limit = 50;
};

/**
 * @brief Composes the `analytics.overview` result from the hot-path click
 * aggregate, the active-link count, and the admin-analytics identity/risk reads
 * (ADR 0004 §6/§12).
 *
 * Reuses `analytics::IClickEventRepository::GetAggregateStats` for the real
 * redirect totals and series, `app::ILinkLister` for the active link count, and
 * `storage::IAdminAnalyticsRepository` for the (currently-zero) identity/risk
 * overlays. The hot-path click repository is **not** modified.
 *
 * Lifetime: every collaborator is borrowed by reference and must outlive this
 * service; the service stores no owning pointer. Thread-safety: the service is
 * stateless beyond its references and runs on the admin thread; each
 * collaborator is independently safe for the concurrent read it performs here
 * (the in-memory click repository guards every call with a mutex; the link
 * lister follows its backing store's documented thread-safety; the admin
 * analytics repository holds only immutable config in this task).
 */
class AdminAnalyticsService
{
public:
    ///< Finest-bucket worst case: hour buckets across the 366-day span cap give
    ///< `366 * 24 + 1 == 8785` points (the `+1` is the inclusive final bucket).
    ///< The redirect series is capped here and the worst case is allowed
    ///< knowingly (an admin endpoint; ~0.3 MB zero-filled body).
    static constexpr std::size_t k_max_series_points = 8785;

    ///< Default window length when `from`/`to` are omitted: the last 24 hours.
    static constexpr long long k_default_range_seconds = 24LL * 60LL * 60LL;

    ///< Maximum inclusive span, in seconds (366 days), matching
    ///< `AggregateQueryValidator` and the admin `TimeRange` cap.
    static constexpr long long k_max_span_seconds = 366LL * 24LL * 60LL * 60LL;

    ///< Inclusive upper bound on an accepted `from`/`to` epoch (4,000,000,000
    ///< s, ~2096-10-02 UTC). Rejecting anything above it keeps the internal
    ///< `to_incl + 1` conversion and every span/bucket arithmetic far from
    ///< `long long` overflow (ADR 0004 §12 / Task 03.0 review item 2). Mirrored
    ///< at the HTTP layer by `admin::k_admin_max_epoch_seconds` in
    ///< `TimeRange::parse`.
    static constexpr long long k_max_epoch_seconds = 4'000'000'000LL;

    /**
     * @brief Binds the service to its collaborators (all borrowed by
     * reference; each must outlive this service).
     * @param clicks The hot-path click-event aggregate source.
     * @param links The browse port used for the active-link count.
     * @param identity The admin-analytics identity/risk reads.
     * @param clock Clock used for the default range's "now"; inject a
     * `ManualClock` in tests.
     * @param link_service Optional single-link read service (`GetLink`), used
     * by the per-link reads (`analytics.link` and its sub-resources) to fetch
     * the link's url/status/created_at/updated_at and to decide `not_found`.
     * Borrowed by pointer; must outlive this service. `nullptr` disables the
     * per-link reads (they return @ref AdminLinkReadStatus::repository_error);
     * the production composition always supplies it, and `analytics.overview`
     * never needs it (so the overview-only tests pass `nullptr`).
     */
    AdminAnalyticsService(
        analytics::IClickEventRepository& clicks,
        app::ILinkLister& links,
        storage::IAdminAnalyticsRepository& identity,
        const IClock& clock,
        const app::LinkCommandService* link_service = nullptr);

    /**
     * @brief Sets whether public tracking is effectively enabled (Task 06.0
     * subtask 06; ruling 7, ADR 0004 §10).
     *
     * `tracking.available` is the conjunction of this flag and the repository's
     * `isTrackingAvailable` existence probe: `available = tracking_enabled AND
     * (>=1 tracking_event row)`. The composition root sets this to the
     * **effective** `--fingerprint-tracking-enabled` value (after the force-off
     * rule — `false` when admin is disabled or the worker refused to
     * construct), so a dashboard never reports tracking available when nothing
     * is writing. Defaults to `false` (every existing call site is unchanged —
     * tracking off).
     * @param enabled The effective tracking-enabled state.
     */
    void setTrackingEnabled(bool enabled) noexcept;

    /**
     * @brief Computes the overview for @p query.
     *
     * Resolves the range (defaulting to the last 24 hours when `from`/`to` are
     * omitted), validates it (both-or-neither, `from <= to`, span `<= 366`
     * days), reads the real click aggregate + active-link count, overlays the
     * identity/risk totals and suspicious series, and zero-fills the redirect
     * series across every bucket in the range (capped at
     * @ref k_max_series_points).
     *
     * An empty database yields a correct zero-state result with
     * @ref AnalyticsOverviewStatus::ok (never an error). No audit row is
     * written (a read).
     *
     * @param query The resolved query (inclusive wire epochs).
     * @param[out] out Receives the result on @ref AnalyticsOverviewStatus::ok;
     * left unmodified otherwise. Must be non-null.
     * @param[out] error If non-null and the result is not `ok`, receives a
     * fixed, value-free reason; left untouched on success.
     * @return The outcome category (see @ref AnalyticsOverviewStatus).
     */
    AnalyticsOverviewStatus overview(const AnalyticsOverviewQuery& query,
                                     AnalyticsOverviewResult* out,
                                     std::string* error) const;

    /**
     * @brief Serializes a result to its canonical `analytics.overview` JSON.
     *
     * Emits `{range{from,to,bucket}, totals{...}, series{redirects[],
     * suspicious[]}, tracking{available}}` with every key present (ADR 0004
     * §6). Numbers are bare integers; `bucket` is a JSON string via the shared
     * escaper; `tracking.available` is a JSON boolean carried from
     * @ref AnalyticsOverviewResult::tracking_available.
     * @param result The result to serialize.
     * @return The canonical JSON object text.
     */
    static std::string serialize(const AnalyticsOverviewResult& result);

    /**
     * @brief Computes the enriched URL-pair list (`analytics.links`).
     *
     * One lister pass supplies each row's link fields and **lifetime** redirect
     * / last-redirect (from the per-item stats — no N+1, no second whole-store
     * scan); **one** batched @ref
     * storage::IAdminAnalyticsRepository::perSlugCounts call keyed by the
     * page's slugs supplies every row's distinct-visitor/ip/ fingerprint and
     * `suspicious_pct` figures (`0` while tracking is unavailable). The
     * top-level `tracking.available` flag is read once.
     *
     * Complexity: one `ILinkLister::list` call + one `perSlugCounts` call per
     * request, independent of the page size (the row loop is O(page)).
     *
     * @param query The resolved list query (filters, sort, page, identity
     * range).
     * @param[out] out_json Receives the serialized `{items,offset,limit,total,
     * tracking{available}}` on success; must be non-null. Left unmodified
     * otherwise.
     * @param[out] error If non-null and the result is not `ok`, receives a
     * fixed, value-free reason.
     * @return The outcome category. A read; never writes an audit row.
     */
    AdminLinkReadStatus linksList(const AdminLinksListQuery& query,
                                  std::string* out_json,
                                  std::string* error) const;

    /**
     * @brief Computes the per-link detail summary (`analytics.link`).
     *
     * `url`/`status`/`created_at`/`updated_at` come from the link store (so a
     * well-formed unknown slug is @ref AdminLinkReadStatus::not_found); the
     * range-windowed `redirects`/`successful`/`failed`/`last_redirect` come
     * from
     * **one** `GetAggregateStats` call (single slug); the identity figures and
     * `suspicious_pct` from one `perSlugCounts` call. `tracking.available` sits
     * top-level.
     * @param query The resolved slug + range query.
     * @param[out] out_json Receives the serialized detail object; must be
     * non-null.
     * @param[out] error If non-null and not `ok`, receives a value-free reason.
     * @return The outcome category.
     */
    AdminLinkReadStatus linkDetail(const AdminLinkRangeQuery& query,
                                   std::string* out_json,
                                   std::string* error) const;

    /**
     * @brief Computes the per-link redirect time series
     * (`analytics.link_timeseries`).
     *
     * Buckets come from `GetAggregateStats`, zero-filled across the range with
     * the **same** bucket code the overview uses (@ref buildRedirectSeries).
     * @param query The resolved slug + range query.
     * @param bucket The bucket granularity (`hour`/`day`/`week`).
     * @param[out] out_json Receives `{buckets:[{bucket_start,count}]}`; must be
     * non-null.
     * @param[out] error If non-null and not `ok`, receives a value-free reason.
     * @return The outcome category (`not_found` for an unknown slug).
     */
    AdminLinkReadStatus linkTimeseries(const AdminLinkRangeQuery& query,
                                       analytics::AggregateBucket bucket,
                                       std::string* out_json,
                                       std::string* error) const;

    ///< Upper bound on the number of most-recent matching click events scanned
    ///< to build a per-link referrer breakdown (`analytics.link_referrers`).
    ///< When the slug has more matching events in the range than this, the scan
    ///< stops and the result carries `truncated:true` ("based on the most
    ///< recent N events"). A read-side bound only; the redirect/ingest path is
    ///< untouched.
    static constexpr std::size_t k_referrer_event_scan_cap = 50000;

    ///< Upper bound on the number of distinct referrers tracked while scanning.
    ///< Beyond it, a never-seen referrer is dropped and the result carries
    ///< `truncated:true` (bounds the per-request map size on hostile input).
    static constexpr std::size_t k_referrer_distinct_cap = 1000;

    /**
     * @brief Computes the per-link referrer breakdown
     * (`analytics.link_referrers`) from the **click-event** store for the EXACT
     * slug within the range.
     *
     * Real data now (not a pre-05.0 zero-state): every click event stores a
     * sanitised `referrer` (already credentials/query/fragment-stripped and
     * length-capped by `ClickEventSanitizer`), so this pages the newest
     * matching events via `IClickEventRepository::ListEvents` with the
     * exact-slug `ClickEventQuery` (never a substring `q`; the hot-path
     * repository is **not** modified) and counts them by the stored referrer
     * string **exactly as stored** — no host extraction or other normalisation
     * in this subtask. A missing/empty referrer is one group returned as the
     * empty string `""` (the console labels it "Direct / none"). Each referrer
     * is JSON-escaped and hard-capped on output like the event strings.
     *
     * Bounded work (worst case): at most @ref k_referrer_event_scan_cap events
     * are scanned (in pages of `kMaxClickEventPageSize`, each `ListEvents` call
     * locks the store internally — the mutex is never held across the whole
     * scan) and at most @ref k_referrer_distinct_cap distinct referrers are
     * tracked. When either bound is hit the result carries `truncated:true`
     * (else `false`). Ordering is count-descending then referrer-ascending;
     * `total` is the number of distinct referrers found within the bounds; the
     * page is `offset`/`limit`.
     *
     * @param query The resolved slug + range query.
     * @param offset Paging offset over the distinct-referrer list.
     * @param limit Paging limit (clamped by the handler).
     * @param[out] out_json Receives
     * `{items:[{referrer,count}],offset,limit,total, truncated}`; must be
     * non-null.
     * @param[out] error If non-null and not `ok`, receives a value-free reason.
     * @param scan_cap Test seam: overrides @ref k_referrer_event_scan_cap so a
     * test can exercise the `truncated` path with a small bound; defaults to
     * the production cap.
     * @return The outcome category (`not_found` for an unknown slug).
     */
    AdminLinkReadStatus linkReferrers(
        const AdminLinkRangeQuery& query,
        std::size_t offset,
        std::size_t limit,
        std::string* out_json,
        std::string* error,
        std::size_t scan_cap = k_referrer_event_scan_cap) const;

    /**
     * @brief Computes the per-link masked visitor summaries
     * (`analytics.link_visitors`; ADR 0004 §11).
     *
     * An empty page with top-level `tracking{available:false}` while tracking
     * is unavailable; masked identifiers only.
     * @param slug The exact slug (already validated).
     * @param offset Paging offset.
     * @param limit Paging limit (clamped by the handler).
     * @param[out] out_json Receives `{items:[...],offset,limit,total,
     * tracking{available}}`; must be non-null.
     * @param[out] error If non-null and not `ok`, receives a value-free reason.
     * @return The outcome category (`not_found` for an unknown slug).
     */
    AdminLinkReadStatus linkVisitors(const std::string& slug,
                                     std::size_t offset,
                                     std::size_t limit,
                                     std::string* out_json,
                                     std::string* error) const;

    /**
     * @brief Computes the per-link recent redirect events
     * (`analytics.link_events`; T-158/T-159/T-160).
     *
     * Backed by `IClickEventRepository::ListEvents` with the **exact** slug
     * filter (never the substring `q`), newest first. The projection is exactly
     * `event_id`, `occurred_at`, `status_code`, `domain`, `referrer`,
     * `user_agent` — **no** `client_id_hash`, no `link_id`, no `slug`. The
     * attacker-controlled `referrer`/`user_agent`/`domain` are already capped
     * by `ClickEventSanitizer` at ingest (referrer 512 / user_agent 512 /
     * domain 255 bytes) and are additionally hard-capped on output and
     * JSON-escaped.
     * @param query The resolved slug + range + status + paging query.
     * @param[out] out_json Receives `{items:[...],offset,limit,total}`; must be
     * non-null.
     * @param[out] error If non-null and not `ok`, receives a value-free reason.
     * @return The outcome category (`not_found` for an unknown slug;
     * `invalid_range` for a bad range or an out-of-band `status_code`).
     */
    AdminLinkReadStatus linkEvents(const AdminLinkEventsQuery& query,
                                   std::string* out_json,
                                   std::string* error) const;

    ///< Defensive output cap (bytes) on each attacker-controlled event string
    ///< (`referrer`/`user_agent`/`domain`) before JSON-escaping, in case a row
    ///< predates the ingest sanitiser's caps (512/512/255). Larger than any
    ///< sanitiser cap, so a normally-sanitised value is never truncated here.
    static constexpr std::size_t k_event_string_output_cap = 1024;

private:
    /**
     * @brief Resolves and validates an inclusive wire range into a half-open
     * `[from_incl, to_excl)` window, applying the default (last 24h) when both
     * are absent.
     * @param from Inclusive wire start (or unset).
     * @param to Inclusive wire end (or unset).
     * @param[out] from_incl Receives the inclusive start on success.
     * @param[out] to_incl Receives the inclusive end on success.
     * @return `AnalyticsOverviewStatus::ok` on a valid range, else
     * `invalid_range`.
     */
    AnalyticsOverviewStatus resolveRange(const std::optional<long long>& from,
                                         const std::optional<long long>& to,
                                         long long* from_incl,
                                         long long* to_incl) const;

    /**
     * @brief Checks whether a link exists for @p slug via the link service.
     * @param slug The exact slug.
     * @param[out] exists Receives existence on success.
     * @return `ok` when the lookup ran (with @p exists set), `repository_error`
     * when the link service is absent or the read failed.
     */
    AdminLinkReadStatus lookupLinkExists(const std::string& slug,
                                         bool* exists) const;

    /**
     * @brief Zero-fills a dense redirect series across a bucket grid (shared by
     * the overview and the per-link timeseries, so the bucket code lives once).
     * @param time_buckets The non-empty buckets returned by
     * `GetAggregateStats`.
     * @param from_incl Inclusive range start, UTC epoch seconds.
     * @param to_incl Inclusive range end, UTC epoch seconds.
     * @param bucket The bucket granularity.
     * @return The dense ascending series, capped at @ref k_max_series_points.
     */
    static std::vector<AnalyticsOverviewSeriesPoint> buildRedirectSeries(
        const std::vector<analytics::TimeBucketCount>& time_buckets,
        long long from_incl,
        long long to_incl,
        analytics::AggregateBucket bucket);

    ///< Hot-path click aggregate source; borrowed, must outlive this.
    analytics::IClickEventRepository& m_clicks_;

    ///< Browse port for the active-link count; borrowed, must outlive this.
    app::ILinkLister& m_links_;

    ///< Admin-analytics identity/risk reads; borrowed, must outlive this.
    storage::IAdminAnalyticsRepository& m_identity_;

    ///< Clock for the default range's "now"; borrowed, must outlive this.
    const IClock& m_clock_;

    ///< Single-link read service for the per-link reads; borrowed by pointer,
    ///< may be null (then the per-link reads report `repository_error`). Must
    ///< outlive this service when non-null.
    const app::LinkCommandService* m_link_service_ = nullptr;

    ///< Effective `--fingerprint-tracking-enabled` state (ANDed into every
    ///< `tracking.available` signal; Task 06.0 ruling 7). `false` by default so
    ///< the availability flag is `false` until tracking is actually wired on.
    bool m_tracking_enabled_ = false;
};

}  // namespace admin
}  // namespace url_shortener
