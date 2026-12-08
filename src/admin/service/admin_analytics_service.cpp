#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "url_shortener/admin/service/admin_analytics_service.hpp"

#include "url_shortener/admin/service/masking_service.hpp"
#include "url_shortener/admin/service/privacy_policy.hpp"
#include "url_shortener/analytics/aggregate_stats.hpp"
#include "url_shortener/analytics/click_event.hpp"
#include "url_shortener/analytics/click_event_query.hpp"
#include "url_shortener/analytics/click_event_sanitizer.hpp"
#include "url_shortener/analytics/i_click_event_repository.hpp"
#include "url_shortener/app/link_command_service.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/core/utils.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/observability/logger_factory.hpp"
#include "url_shortener/storage/i_admin_analytics_repository.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

using analytics::AggregateBucket;

/**
 * @brief Bucket width in seconds for an aggregate bucket.
 * @param bucket The bucket granularity.
 * @return `3600` (hour), `86400` (day), or `604800` (week).
 */
long long bucket_width_seconds(AggregateBucket bucket)
{
    switch (bucket) {
        case AggregateBucket::hour:
            return 3600LL;
        case AggregateBucket::day:
            return 86400LL;
        case AggregateBucket::week:
            return 604800LL;
    }
    return 86400LL;
}

/**
 * @brief Symbolic bucket token for the result range (`hour`/`day`/`week`).
 * @param bucket The bucket granularity.
 * @return The lower-case token.
 */
const char* bucket_token(AggregateBucket bucket)
{
    switch (bucket) {
        case AggregateBucket::hour:
            return "hour";
        case AggregateBucket::day:
            return "day";
        case AggregateBucket::week:
            return "week";
    }
    return "day";
}

/**
 * @brief Maps an analytics bucket to the storage port's bucket enum.
 * @param bucket The aggregate bucket granularity.
 * @return The matching `storage::AnalyticsBucket`.
 */
storage::AnalyticsBucket to_storage_bucket(AggregateBucket bucket)
{
    switch (bucket) {
        case AggregateBucket::hour:
            return storage::AnalyticsBucket::hour;
        case AggregateBucket::day:
            return storage::AnalyticsBucket::day;
        case AggregateBucket::week:
            return storage::AnalyticsBucket::week;
    }
    return storage::AnalyticsBucket::day;
}

/**
 * @brief Epoch seconds of a time point.
 */
long long to_epoch(std::chrono::system_clock::time_point tp)
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               tp.time_since_epoch())
        .count();
}

/**
 * @brief Time point from epoch seconds.
 */
std::chrono::system_clock::time_point from_epoch(long long s)
{
    return std::chrono::system_clock::time_point {std::chrono::seconds(s)};
}

/**
 * @brief Appends `suspicious_pct` as a JSON number in `0..100` with at most one
 * decimal place (integer when the value is whole), per Task 04.0 ruling (b).
 * @param out The buffer to append to.
 * @param suspicious Suspicious-event count (numerator).
 * @param total Total-event count (denominator); `0` yields `0`.
 */
void append_suspicious_pct(std::string* out,
                           std::uint64_t suspicious,
                           std::uint64_t total)
{
    if (total == 0 || suspicious == 0) {
        *out += "0";
        return;
    }
    // Round to one decimal in integer arithmetic (tenths of a percent), then
    // drop a trailing `.0` so a whole percentage serializes as an integer.
    const std::uint64_t capped =
        suspicious > total ? total : suspicious;  // never exceed 100%
    const long long tenths =
        static_cast<long long>((capped * 1000ULL + total / 2) / total);
    const long long whole = tenths / 10;
    const long long frac = tenths % 10;
    *out += std::to_string(whole);
    if (frac != 0) {
        *out += ".";
        *out += std::to_string(frac);
    }
}

/**
 * @brief Appends an optional string as a JSON string, or `null` when absent.
 */
void append_opt_string(std::string* out,
                       const std::optional<std::string>& value)
{
    if (value.has_value()) {
        *out += jsonString(*value);
    }
    else {
        *out += "null";
    }
}

/**
 * @brief Hard-caps an attacker-controlled event string on output (defence for a
 * pre-sanitiser row) to @ref AdminAnalyticsService::k_event_string_output_cap.
 */
std::string cap_event_string(const std::string& value)
{
    if (value.size() <= AdminAnalyticsService::k_event_string_output_cap) {
        return value;
    }
    return value.substr(0, AdminAnalyticsService::k_event_string_output_cap);
}

/**
 * @brief Appends one `[{"bucket_start":n,"count":n},...]` array to @p out.
 */
void append_series(std::string* out,
                   const std::vector<AnalyticsOverviewSeriesPoint>& series)
{
    *out += "[";
    bool first = true;
    for (const AnalyticsOverviewSeriesPoint& point : series) {
        if (!first) {
            *out += ",";
        }
        first = false;
        *out += "{\"bucket_start\":";
        *out += std::to_string(point.bucket_start);
        *out += ",\"count\":";
        *out += std::to_string(point.count);
        *out += "}";
    }
    *out += "]";
}

}  // namespace

AdminAnalyticsService::AdminAnalyticsService(
    analytics::IClickEventRepository& clicks,
    app::ILinkLister& links,
    storage::IAdminAnalyticsRepository& identity,
    const IClock& clock,
    const app::LinkCommandService* link_service)
    : m_clicks_(clicks)
    , m_links_(links)
    , m_identity_(identity)
    , m_clock_(clock)
    , m_link_service_(link_service)
{
}

void AdminAnalyticsService::setTrackingEnabled(bool enabled) noexcept
{
    m_tracking_enabled_ = enabled;
}

AnalyticsOverviewStatus AdminAnalyticsService::resolveRange(
    const std::optional<long long>& from,
    const std::optional<long long>& to,
    long long* from_incl,
    long long* to_incl) const
{
    if (from.has_value() != to.has_value()) {
        return AnalyticsOverviewStatus::invalid_range;
    }
    long long f = 0;
    long long t = 0;
    if (from.has_value()) {
        f = *from;
        t = *to;
    }
    else {
        t = to_epoch(m_clock_.now());
        f = t - k_default_range_seconds;
    }
    if (f > k_max_epoch_seconds || t > k_max_epoch_seconds) {
        return AnalyticsOverviewStatus::invalid_range;
    }
    if (f > t) {
        return AnalyticsOverviewStatus::invalid_range;
    }
    if (t - f > k_max_span_seconds) {
        return AnalyticsOverviewStatus::invalid_range;
    }
    *from_incl = f;
    *to_incl = t;
    return AnalyticsOverviewStatus::ok;
}

std::vector<AnalyticsOverviewSeriesPoint>
AdminAnalyticsService::buildRedirectSeries(
    const std::vector<analytics::TimeBucketCount>& time_buckets,
    long long from_incl,
    long long to_incl,
    analytics::AggregateBucket bucket)
{
    const long long width = bucket_width_seconds(bucket);
    std::unordered_map<long long, std::uint64_t> by_bucket;
    by_bucket.reserve(time_buckets.size());
    for (const analytics::TimeBucketCount& tb : time_buckets) {
        by_bucket[to_epoch(tb.bucket_start)] = tb.count;
    }
    std::vector<AnalyticsOverviewSeriesPoint> series;
    const long long aligned_from = (from_incl / width) * width;
    for (long long start = aligned_from;
         start <= to_incl && series.size() < k_max_series_points;
         start += width)
    {
        AnalyticsOverviewSeriesPoint point;
        point.bucket_start = start;
        const auto it = by_bucket.find(start);
        point.count = it == by_bucket.end() ? 0 : it->second;
        series.push_back(point);
    }
    return series;
}

AdminLinkReadStatus AdminAnalyticsService::lookupLinkExists(
    const std::string& slug, bool* exists) const
{
    if (m_link_service_ == nullptr) {
        return AdminLinkReadStatus::repository_error;
    }
    app::GetLinkQuery q;
    q.by = app::GetLinkBy::slug;
    q.value = slug;
    const app::Result<app::LinkView> got = m_link_service_->GetLink(q);
    if (got.ok() && got.value.has_value()) {
        *exists = true;
        return AdminLinkReadStatus::ok;
    }
    if (got.error.code == app::AppErrorCode::not_found) {
        *exists = false;
        return AdminLinkReadStatus::ok;
    }
    return AdminLinkReadStatus::repository_error;
}

AnalyticsOverviewStatus AdminAnalyticsService::overview(
    const AnalyticsOverviewQuery& query,
    AnalyticsOverviewResult* out,
    std::string* error) const
{
    if (out == nullptr) {
        return AnalyticsOverviewStatus::repository_error;
    }

    // 1. Resolve and validate the inclusive range (shared helper; the default
    // is
    //    the last 24 hours ending at the injected clock's "now"). Far-future
    //    epochs and over-366-day spans are rejected so `to_incl + 1` and bucket
    //    arithmetic can never approach `long long` overflow (review item 2).
    long long from_incl = 0;
    long long to_incl = 0;
    if (resolveRange(query.from, query.to, &from_incl, &to_incl)
        != AnalyticsOverviewStatus::ok)
    {
        if (error != nullptr) {
            *error = "invalid range";
        }
        return AnalyticsOverviewStatus::invalid_range;
    }

    AnalyticsOverviewResult result;
    result.range_from = from_incl;
    result.range_to = to_incl;
    result.bucket = bucket_token(query.bucket);

    // 2. Real redirect totals + series from the hot-path click aggregate. The
    //    inclusive wire `to` becomes the half-open `[from, to)` exclusive
    //    bound.
    analytics::AggregateQuery agg;
    agg.from = from_epoch(from_incl);
    agg.to = from_epoch(to_incl + 1);
    agg.bucket = query.bucket;
    if (!query.slug.empty()) {
        agg.slug = query.slug;
    }
    if (!query.link_id.empty()) {
        agg.link_id = query.link_id;
    }
    analytics::AggregateStats stats;
    analytics::AnalyticsError agg_error;
    if (!m_clicks_.GetAggregateStats(agg, &stats, &agg_error)) {
        if (error != nullptr) {
            *error = "click aggregate read failed";
        }
        return AnalyticsOverviewStatus::repository_error;
    }
    result.redirects = stats.total_attempts;
    result.successful_redirects = stats.successful_redirects;
    result.failed_redirects = stats.total_attempts >= stats.successful_redirects
        ? stats.total_attempts - stats.successful_redirects
        : 0;

    // Zero-fill the redirect series across every bucket in the range (shared
    // helper, reused by the per-link timeseries so the bucket code lives once).
    result.series_redirects = buildRedirectSeries(
        stats.time_buckets, from_incl, to_incl, query.bucket);

    // 3. Active-link count (real).
    app::LinkListQuery link_query;
    link_query.status = app::list_status::active;
    link_query.offset = 0;
    link_query.limit = 1;
    const app::Result<app::LinkListPage> listed = m_links_.list(link_query);
    if (!listed.ok() || !listed.value.has_value()) {
        if (error != nullptr) {
            *error = "active link count read failed";
        }
        return AnalyticsOverviewStatus::repository_error;
    }
    result.active_url_pairs = static_cast<std::uint64_t>(listed.value->total);

    // 4. Identity/risk overlays (zero until Tasks 05.0/06.0 populate the
    // tables).
    storage::AnalyticsRange identity_range;
    identity_range.from_epoch_seconds = from_incl;
    identity_range.to_epoch_seconds = to_incl + 1;
    identity_range.slug = query.slug;
    identity_range.link_id = query.link_id;

    storage::IdentityCounts identity_counts;
    std::string identity_error;
    if (!m_identity_.distinctIdentityCounts(
            identity_range, &identity_counts, &identity_error))
    {
        if (error != nullptr) {
            *error = "identity count read failed";
        }
        return AnalyticsOverviewStatus::repository_error;
    }
    result.unique_visitor_profiles = identity_counts.unique_visitor_profiles;
    result.unique_fingerprints = identity_counts.unique_fingerprints;
    result.unique_ips = identity_counts.unique_ips;

    storage::RiskCounts risk_counts;
    std::string risk_error;
    if (!m_identity_.riskCounts(identity_range, &risk_counts, &risk_error)) {
        if (error != nullptr) {
            *error = "risk count read failed";
        }
        return AnalyticsOverviewStatus::repository_error;
    }
    result.suspicious_events = risk_counts.suspicious_events;
    result.bot_events = risk_counts.bot_events;
    result.tampering_events = risk_counts.tampering_events;
    result.fingerprint_regeneration_attempts =
        risk_counts.fingerprint_regeneration_attempts;

    std::vector<storage::AnalyticsSeriesPoint> suspicious;
    std::string suspicious_error;
    if (!m_identity_.suspiciousSeries(identity_range,
                                      to_storage_bucket(query.bucket),
                                      &suspicious,
                                      &suspicious_error))
    {
        if (error != nullptr) {
            *error = "suspicious series read failed";
        }
        return AnalyticsOverviewStatus::repository_error;
    }
    // Empty until 05.0/06.0 populate tracking_event; when populated, the series
    // is capped the same way as the redirect series.
    for (const storage::AnalyticsSeriesPoint& point : suspicious) {
        if (result.series_suspicious.size() >= k_max_series_points) {
            break;
        }
        AnalyticsOverviewSeriesPoint out_point;
        out_point.bucket_start = point.bucket_start_epoch_seconds;
        out_point.count = point.count;
        result.series_suspicious.push_back(out_point);
    }

    // 5. Tracking-availability flag (real state through the port). A failure
    //    reading it must NOT fail the whole overview: report `available:false`
    //    and log once (value-free) so a transient identity-store error degrades
    //    the flag, not the dashboard (ADR 0004 §12 / review item 1).
    bool tracking_available = false;
    std::string tracking_error;
    if (m_identity_.isTrackingAvailable(&tracking_available, &tracking_error)) {
        // Conjunct (ruling 7): available only when tracking is effectively
        // enabled AND at least one tracking_event row exists.
        result.tracking_available = m_tracking_enabled_ && tracking_available;
    }
    else {
        result.tracking_available = false;
        static std::atomic<bool> logged {false};
        if (!logged.exchange(true)) {
            observability::LoggerFactory::Component("admin_analytics")
                .warn(
                    "tracking availability read failed; reporting unavailable",
                    {{"component", "admin_analytics"}});
        }
    }

    *out = std::move(result);
    return AnalyticsOverviewStatus::ok;
}

std::string AdminAnalyticsService::serialize(
    const AnalyticsOverviewResult& result)
{
    std::string out = "{\"range\":{\"from\":";
    out += std::to_string(result.range_from);
    out += ",\"to\":";
    out += std::to_string(result.range_to);
    out += ",\"bucket\":";
    out += jsonString(result.bucket);
    out += "},\"totals\":{\"redirects\":";
    out += std::to_string(result.redirects);
    out += ",\"successful_redirects\":";
    out += std::to_string(result.successful_redirects);
    out += ",\"failed_redirects\":";
    out += std::to_string(result.failed_redirects);
    out += ",\"active_url_pairs\":";
    out += std::to_string(result.active_url_pairs);
    out += ",\"unique_visitor_profiles\":";
    out += std::to_string(result.unique_visitor_profiles);
    out += ",\"unique_fingerprints\":";
    out += std::to_string(result.unique_fingerprints);
    out += ",\"unique_ips\":";
    out += std::to_string(result.unique_ips);
    out += ",\"suspicious_events\":";
    out += std::to_string(result.suspicious_events);
    out += ",\"bot_events\":";
    out += std::to_string(result.bot_events);
    out += ",\"tampering_events\":";
    out += std::to_string(result.tampering_events);
    out += ",\"fingerprint_regeneration_attempts\":";
    out += std::to_string(result.fingerprint_regeneration_attempts);
    out += "},\"series\":{\"redirects\":";
    append_series(&out, result.series_redirects);
    out += ",\"suspicious\":";
    append_series(&out, result.series_suspicious);
    out += "},\"tracking\":{\"available\":";
    out += result.tracking_available ? "true" : "false";
    out += "}}";
    return out;
}

namespace
{

/**
 * @brief Reads the tracking-availability flag as the conjunction of the
 * effective tracking-enabled state and the repository existence probe (ruling
 * 7); a read failure degrades to `false` (never fails the whole read), matching
 * the overview's handling.
 * @param identity The admin-analytics repository (existence probe).
 * @param tracking_enabled The effective `--fingerprint-tracking-enabled` state.
 * @return `true` only when @p tracking_enabled and at least one tracking_event
 * row exists.
 */
bool read_tracking_available(storage::IAdminAnalyticsRepository& identity,
                             bool tracking_enabled)
{
    if (!tracking_enabled) {
        return false;
    }
    bool available = false;
    std::string error;
    if (identity.isTrackingAvailable(&available, &error)) {
        return available;
    }
    return false;
}

/**
 * @brief Maps a `from?`/`to?` pair onto an inclusive-to-half-open
 * `storage::AnalyticsRange` for a single slug (`to_incl + 1` exclusive bound).
 */
storage::AnalyticsRange identity_range_for(const std::string& slug,
                                           long long from_incl,
                                           long long to_incl)
{
    storage::AnalyticsRange range;
    range.from_epoch_seconds = from_incl;
    range.to_epoch_seconds = to_incl + 1;
    range.slug = slug;
    return range;
}

}  // namespace

AdminLinkReadStatus AdminAnalyticsService::linksList(
    const AdminLinksListQuery& query,
    std::string* out_json,
    std::string* error) const
{
    if (out_json == nullptr) {
        return AdminLinkReadStatus::repository_error;
    }

    // The identity figures are range-scoped; the redirect/last-redirect figures
    // are LIFETIME (from the lister's per-item stats). An absent from/to scopes
    // the identity batch to all-time [0, now]; redirect counts are unaffected.
    long long from_incl = 0;
    long long to_incl = 0;
    if (query.from.has_value() || query.to.has_value()) {
        if (resolveRange(query.from, query.to, &from_incl, &to_incl)
            != AnalyticsOverviewStatus::ok)
        {
            if (error != nullptr) {
                *error = "invalid range";
            }
            return AdminLinkReadStatus::invalid_range;
        }
    }
    else {
        from_incl = 0;
        to_incl = to_epoch(m_clock_.now());
    }

    // One lister pass for the whole page (link fields + lifetime stats). The
    // token->enum mapping mirrors `link.list`.
    app::LinkListQuery lister_query;
    if (query.status == "all") {
        lister_query.status = app::list_status::all;
    }
    else if (query.status == "disabled") {
        lister_query.status = app::list_status::disabled;
    }
    else if (query.status == "expired") {
        lister_query.status = app::list_status::expired;
    }
    else if (query.status == "deleted") {
        lister_query.status = app::list_status::deleted;
    }
    else {
        lister_query.status = app::list_status::active;
    }
    if (!query.q.empty()) {
        lister_query.q = query.q;
    }
    if (!query.tag.empty()) {
        lister_query.tag = query.tag;
    }
    if (!query.campaign.empty()) {
        lister_query.campaign = query.campaign;
    }
    if (query.sort == "slug") {
        lister_query.sort = app::list_sort::slug;
    }
    else if (query.sort == "updated_at") {
        lister_query.sort = app::list_sort::updated_at;
    }
    else {
        lister_query.sort = app::list_sort::created_at;
    }
    lister_query.descending = query.descending;
    lister_query.offset = query.offset;
    lister_query.limit = query.limit;

    const app::Result<app::LinkListPage> listed = m_links_.list(lister_query);
    if (!listed.ok() || !listed.value.has_value()) {
        if (listed.error.code == app::AppErrorCode::invalid_field) {
            if (error != nullptr) {
                *error = "invalid list query";
            }
            return AdminLinkReadStatus::invalid_range;
        }
        if (error != nullptr) {
            *error = "link list read failed";
        }
        return AdminLinkReadStatus::repository_error;
    }
    const app::LinkListPage& page = *listed.value;

    // ONE batched identity/risk read keyed by the page's slugs (no N+1).
    std::vector<std::string> slugs;
    slugs.reserve(page.items.size());
    for (const app::LinkView& view : page.items) {
        slugs.push_back(view.slug);
    }
    std::map<std::string, storage::SlugIdentityCounts> counts;
    std::string counts_error;
    if (!m_identity_.perSlugCounts(identity_range_for("", from_incl, to_incl),
                                   slugs,
                                   &counts,
                                   &counts_error))
    {
        if (error != nullptr) {
            *error = "identity batch read failed";
        }
        return AdminLinkReadStatus::repository_error;
    }

    std::string items = "[";
    bool first = true;
    for (const app::LinkView& view : page.items) {
        if (!first) {
            items += ",";
        }
        first = false;
        const auto it = counts.find(view.slug);
        const storage::SlugIdentityCounts c =
            it == counts.end() ? storage::SlugIdentityCounts {} : it->second;
        items += "{\"slug\":";
        items += jsonString(view.slug);
        items += ",\"url\":";
        items += jsonString(view.target_url);
        items += ",\"created_at\":";
        items += jsonString(view.created_at);
        items += ",\"redirects\":";
        items += std::to_string(view.stats.total_redirects);
        items += ",\"unique_visitors\":";
        items += std::to_string(c.unique_visitors);
        items += ",\"unique_ips\":";
        items += std::to_string(c.unique_ips);
        items += ",\"unique_fingerprints\":";
        items += std::to_string(c.unique_fingerprints);
        items += ",\"last_redirect\":";
        append_opt_string(&items, view.stats.last_accessed_at);
        items += ",\"suspicious_pct\":";
        append_suspicious_pct(&items, c.suspicious_events, c.total_events);
        items += ",\"status\":";
        items += jsonString(linkStatusToString(view.status));
        items += "}";
    }
    items += "]";

    std::string out = "{\"items\":";
    out += items;
    out += ",\"offset\":";
    out += std::to_string(query.offset);
    out += ",\"limit\":";
    out += std::to_string(query.limit);
    out += ",\"total\":";
    out += std::to_string(page.total);
    out += ",\"tracking\":{\"available\":";
    out += read_tracking_available(m_identity_, m_tracking_enabled_) ? "true"
                                                                     : "false";
    out += "}}";
    *out_json = std::move(out);
    return AdminLinkReadStatus::ok;
}

AdminLinkReadStatus AdminAnalyticsService::linkDetail(
    const AdminLinkRangeQuery& query,
    std::string* out_json,
    std::string* error) const
{
    if (out_json == nullptr || m_link_service_ == nullptr) {
        if (error != nullptr) {
            *error = "link read unavailable";
        }
        return AdminLinkReadStatus::repository_error;
    }

    long long from_incl = 0;
    long long to_incl = 0;
    if (resolveRange(query.from, query.to, &from_incl, &to_incl)
        != AnalyticsOverviewStatus::ok)
    {
        if (error != nullptr) {
            *error = "invalid range";
        }
        return AdminLinkReadStatus::invalid_range;
    }

    // The link store is authoritative for existence +
    // url/status/created/updated.
    app::GetLinkQuery get_q;
    get_q.by = app::GetLinkBy::slug;
    get_q.value = query.slug;
    const app::Result<app::LinkView> got = m_link_service_->GetLink(get_q);
    if (!got.ok() || !got.value.has_value()) {
        if (got.error.code == app::AppErrorCode::not_found) {
            return AdminLinkReadStatus::not_found;
        }
        if (error != nullptr) {
            *error = "link read failed";
        }
        return AdminLinkReadStatus::repository_error;
    }
    const app::LinkView& view = *got.value;

    // Range-windowed redirect totals (one GetAggregateStats, single slug).
    analytics::AggregateQuery agg;
    agg.from = from_epoch(from_incl);
    agg.to = from_epoch(to_incl + 1);
    agg.slug = query.slug;
    analytics::AggregateStats stats;
    analytics::AnalyticsError agg_error;
    if (!m_clicks_.GetAggregateStats(agg, &stats, &agg_error)) {
        if (error != nullptr) {
            *error = "click aggregate read failed";
        }
        return AdminLinkReadStatus::repository_error;
    }

    // One per-slug identity/risk read (single-slug batch).
    std::map<std::string, storage::SlugIdentityCounts> counts;
    std::string counts_error;
    if (!m_identity_.perSlugCounts(
            identity_range_for(query.slug, from_incl, to_incl),
            {query.slug},
            &counts,
            &counts_error))
    {
        if (error != nullptr) {
            *error = "identity read failed";
        }
        return AdminLinkReadStatus::repository_error;
    }
    const auto it = counts.find(query.slug);
    const storage::SlugIdentityCounts c =
        it == counts.end() ? storage::SlugIdentityCounts {} : it->second;

    std::string out = "{\"slug\":";
    out += jsonString(view.slug);
    out += ",\"url\":";
    out += jsonString(view.target_url);
    out += ",\"status\":";
    out += jsonString(linkStatusToString(view.status));
    out += ",\"created_at\":";
    out += jsonString(view.created_at);
    out += ",\"updated_at\":";
    out += jsonString(view.updated_at);
    out += ",\"redirects\":";
    out += std::to_string(stats.total_attempts);
    out += ",\"unique_visitors\":";
    out += std::to_string(c.unique_visitors);
    out += ",\"unique_fingerprints\":";
    out += std::to_string(c.unique_fingerprints);
    out += ",\"unique_ips\":";
    out += std::to_string(c.unique_ips);
    out += ",\"suspicious_pct\":";
    append_suspicious_pct(&out, c.suspicious_events, c.total_events);
    out += ",\"last_redirect\":";
    append_opt_string(&out, view.stats.last_accessed_at);
    out += ",\"tracking\":{\"available\":";
    out += read_tracking_available(m_identity_, m_tracking_enabled_) ? "true"
                                                                     : "false";
    out += "}}";
    *out_json = std::move(out);
    return AdminLinkReadStatus::ok;
}

AdminLinkReadStatus AdminAnalyticsService::linkTimeseries(
    const AdminLinkRangeQuery& query,
    analytics::AggregateBucket bucket,
    std::string* out_json,
    std::string* error) const
{
    if (out_json == nullptr) {
        return AdminLinkReadStatus::repository_error;
    }
    long long from_incl = 0;
    long long to_incl = 0;
    if (resolveRange(query.from, query.to, &from_incl, &to_incl)
        != AnalyticsOverviewStatus::ok)
    {
        if (error != nullptr) {
            *error = "invalid range";
        }
        return AdminLinkReadStatus::invalid_range;
    }

    bool exists = false;
    const AdminLinkReadStatus look = lookupLinkExists(query.slug, &exists);
    if (look != AdminLinkReadStatus::ok) {
        if (error != nullptr) {
            *error = "link read failed";
        }
        return look;
    }
    if (!exists) {
        return AdminLinkReadStatus::not_found;
    }

    analytics::AggregateQuery agg;
    agg.from = from_epoch(from_incl);
    agg.to = from_epoch(to_incl + 1);
    agg.bucket = bucket;
    agg.slug = query.slug;
    analytics::AggregateStats stats;
    analytics::AnalyticsError agg_error;
    if (!m_clicks_.GetAggregateStats(agg, &stats, &agg_error)) {
        if (error != nullptr) {
            *error = "click aggregate read failed";
        }
        return AdminLinkReadStatus::repository_error;
    }

    const std::vector<AnalyticsOverviewSeriesPoint> series =
        buildRedirectSeries(stats.time_buckets, from_incl, to_incl, bucket);
    std::string out = "{\"buckets\":";
    append_series(&out, series);
    out += "}";
    *out_json = std::move(out);
    return AdminLinkReadStatus::ok;
}

AdminLinkReadStatus AdminAnalyticsService::linkReferrers(
    const AdminLinkRangeQuery& query,
    std::size_t offset,
    std::size_t limit,
    std::string* out_json,
    std::string* error,
    std::size_t scan_cap) const
{
    if (out_json == nullptr) {
        return AdminLinkReadStatus::repository_error;
    }
    long long from_incl = 0;
    long long to_incl = 0;
    if (resolveRange(query.from, query.to, &from_incl, &to_incl)
        != AnalyticsOverviewStatus::ok)
    {
        if (error != nullptr) {
            *error = "invalid range";
        }
        return AdminLinkReadStatus::invalid_range;
    }

    bool exists = false;
    const AdminLinkReadStatus look = lookupLinkExists(query.slug, &exists);
    if (look != AdminLinkReadStatus::ok) {
        if (error != nullptr) {
            *error = "link read failed";
        }
        return look;
    }
    if (!exists) {
        return AdminLinkReadStatus::not_found;
    }

    // Scan the newest matching click events (EXACT slug), counting by the
    // stored referrer string. Paged so the store mutex is never held across the
    // whole scan; bounded by scan_cap events and k_referrer_distinct_cap
    // referrers.
    std::unordered_map<std::string, std::uint64_t> counts;
    bool truncated = false;
    std::size_t scanned = 0;
    std::size_t page_offset = 0;
    const long long from_excl_bound = from_incl;
    const long long to_excl_bound = to_incl + 1;
    while (scanned < scan_cap) {
        analytics::ClickEventQuery cq;
        cq.slug = query.slug;
        cq.from = from_epoch(from_excl_bound);
        cq.to = from_epoch(to_excl_bound);
        cq.sort_by = analytics::ClickEventSort::occurred_at;
        cq.descending = true;
        cq.offset = page_offset;
        const std::size_t remaining = scan_cap - scanned;
        cq.limit = remaining < analytics::kMaxClickEventPageSize
            ? remaining
            : analytics::kMaxClickEventPageSize;

        analytics::ClickEventPage page;
        analytics::AnalyticsError read_error;
        if (!m_clicks_.ListEvents(cq, &page, &read_error)) {
            if (error != nullptr) {
                *error = "referrer scan failed";
            }
            return AdminLinkReadStatus::repository_error;
        }
        for (const analytics::ClickEvent& e : page.items) {
            // Group by the REDUCED referrer (scheme+host+path; no userinfo,
            // query or fragment) via the single shared rule, so a row stored
            // before ingest sanitisation existed is never surfaced with
            // credentials/query/fragment and `.../p?a=1` and `.../p?a=2` merge
            // into one `.../p` group (T-160). A missing/empty referrer reduces
            // to the "" group ("Direct / none" in the console).
            const std::string key =
                analytics::ClickEventSanitizer::ReduceReferrer(e.referrer);
            const auto it = counts.find(key);
            if (it != counts.end()) {
                ++it->second;
            }
            else if (counts.size() < k_referrer_distinct_cap) {
                counts.emplace(key, 1);
            }
            else {
                truncated =
                    true;  // distinct-referrer cap hit; drop the new key
            }
            ++scanned;
        }
        page_offset += page.items.size();
        // Exhausted the matched events?
        if (page.items.size() < cq.limit || page_offset >= page.total) {
            // Stopped because there are no more events, not because of the cap.
            if (scanned < page.total) {
                truncated = true;  // more events exist beyond scan_cap
            }
            break;
        }
        if (scanned >= scan_cap && scanned < page.total) {
            truncated =
                true;  // event-scan bound hit with more events remaining
        }
    }

    // Order: count desc, then referrer asc (stable tie-break).
    std::vector<std::pair<std::string, std::uint64_t>> rows(counts.begin(),
                                                            counts.end());
    std::sort(rows.begin(),
              rows.end(),
              [](const std::pair<std::string, std::uint64_t>& a,
                 const std::pair<std::string, std::uint64_t>& b)
              {
                  if (a.second != b.second) {
                      return a.second > b.second;
                  }
                  return a.first < b.first;
              });

    std::string items = "[";
    bool first = true;
    for (std::size_t i = offset; i < rows.size() && (i - offset) < limit; ++i) {
        if (!first) {
            items += ",";
        }
        first = false;
        items += "{\"referrer\":";
        items += jsonString(cap_event_string(rows[i].first));
        items += ",\"count\":";
        items += std::to_string(rows[i].second);
        items += "}";
    }
    items += "]";

    std::string out = "{\"items\":";
    out += items;
    out += ",\"offset\":";
    out += std::to_string(offset);
    out += ",\"limit\":";
    out += std::to_string(limit);
    out += ",\"total\":";
    out += std::to_string(rows.size());
    out += ",\"truncated\":";
    out += truncated ? "true" : "false";
    out += "}";
    *out_json = std::move(out);
    return AdminLinkReadStatus::ok;
}

AdminLinkReadStatus AdminAnalyticsService::linkVisitors(
    const std::string& slug,
    std::size_t offset,
    std::size_t limit,
    std::string* out_json,
    std::string* error) const
{
    if (out_json == nullptr) {
        return AdminLinkReadStatus::repository_error;
    }

    bool exists = false;
    const AdminLinkReadStatus look = lookupLinkExists(slug, &exists);
    if (look != AdminLinkReadStatus::ok) {
        if (error != nullptr) {
            *error = "link read failed";
        }
        return look;
    }
    if (!exists) {
        return AdminLinkReadStatus::not_found;
    }

    storage::AnalyticsRange range;
    range.slug = slug;
    storage::VisitorPage page;
    std::string read_error;
    if (!m_identity_.linkVisitors(range, offset, limit, &page, &read_error)) {
        if (error != nullptr) {
            *error = "visitor read failed";
        }
        return AdminLinkReadStatus::repository_error;
    }

    std::string out = "{\"items\":[";
    bool first = true;
    for (const storage::VisitorSummary& row : page.items) {
        if (!first) {
            out += ",";
        }
        first = false;
        // Surrogate visitor id only; never a hash (T-168).
        out += "{\"visitor_id\":";
        out += jsonString(row.visitor_id);
        out += ",\"first_seen_at\":";
        out += std::to_string(row.first_seen_at);
        out += ",\"last_seen_at\":";
        out += std::to_string(row.last_seen_at);
        out += ",\"redirect_count\":";
        out += std::to_string(row.redirect_count);
        out += ",\"risk_level\":";
        out += jsonString(row.risk_level);
        out += "}";
    }
    out += "],\"offset\":";
    out += std::to_string(offset);
    out += ",\"limit\":";
    out += std::to_string(limit);
    out += ",\"total\":";
    out += std::to_string(page.total);
    out += ",\"tracking\":{\"available\":";
    out += read_tracking_available(m_identity_, m_tracking_enabled_) ? "true"
                                                                     : "false";
    out += "}}";
    *out_json = std::move(out);
    return AdminLinkReadStatus::ok;
}

AdminLinkReadStatus AdminAnalyticsService::linkEvents(
    const AdminLinkEventsQuery& query,
    std::string* out_json,
    std::string* error) const
{
    if (out_json == nullptr) {
        return AdminLinkReadStatus::repository_error;
    }
    long long from_incl = 0;
    long long to_incl = 0;
    if (resolveRange(query.from, query.to, &from_incl, &to_incl)
        != AnalyticsOverviewStatus::ok)
    {
        if (error != nullptr) {
            *error = "invalid range";
        }
        return AdminLinkReadStatus::invalid_range;
    }
    if (query.status_code.has_value()
        && (*query.status_code < 100 || *query.status_code > 599))
    {
        if (error != nullptr) {
            *error = "status_code out of range";
        }
        return AdminLinkReadStatus::invalid_range;
    }

    bool exists = false;
    const AdminLinkReadStatus look = lookupLinkExists(query.slug, &exists);
    if (look != AdminLinkReadStatus::ok) {
        if (error != nullptr) {
            *error = "link read failed";
        }
        return look;
    }
    if (!exists) {
        return AdminLinkReadStatus::not_found;
    }

    // Exact-slug filter (never the substring `q`): no other link's events can
    // appear, even when a different link's slug or domain contains this slug
    // (T-158). Newest first; `client_id_hash` is NEVER projected (T-159).
    analytics::ClickEventQuery cq;
    cq.slug = query.slug;
    if (query.status_code.has_value()) {
        cq.status_code = static_cast<std::uint16_t>(*query.status_code);
    }
    cq.from = from_epoch(from_incl);
    cq.to = from_epoch(to_incl + 1);
    cq.sort_by = analytics::ClickEventSort::occurred_at;
    cq.descending = true;
    cq.offset = query.offset;
    cq.limit = query.limit;  // ListEvents clamps to kMaxClickEventPageSize

    analytics::ClickEventPage page;
    analytics::AnalyticsError read_error;
    if (!m_clicks_.ListEvents(cq, &page, &read_error)) {
        if (read_error.code == analytics::AnalyticsErrorCode::validation) {
            if (error != nullptr) {
                *error = "invalid events query";
            }
            return AdminLinkReadStatus::invalid_range;
        }
        if (error != nullptr) {
            *error = "events read failed";
        }
        return AdminLinkReadStatus::repository_error;
    }

    // Project every row through the single masked redirect-event serializer
    // (MaskingService::clickEventColumns) — the same path export.events reuses
    // (subtask 02), so the live read and the export can never drift (C5 single
    // path, T-220/T-222). The column allowlist is EXACTLY these six keys, so
    // client_id_hash, link_id and slug are omitted by construction
    // (T-158/T-159). `domain`/`referrer`/`user_agent` are attacker-controlled
    // and are control-stripped / origin-reduced then length-capped inside the
    // serializer so a row persisted before ingest sanitisation existed is still
    // bounded. The live read labels no slug (nullptr); `occurred_at` is UTC
    // epoch seconds.
    const MaskingService masking {PrivacyPolicy {PrivacyPolicy::Config {}}};
    std::string out = "{\"items\":[";
    bool first = true;
    for (const analytics::ClickEvent& e : page.items) {
        if (!first) {
            out += ",";
        }
        first = false;
        appendMaskedClickEventJson(
            &out, masking, e, k_event_string_output_cap, nullptr);
    }
    out += "],\"offset\":";
    out += std::to_string(query.offset);
    out += ",\"limit\":";
    out += std::to_string(query.limit);
    out += ",\"total\":";
    out += std::to_string(page.total);
    out += "}";
    *out_json = std::move(out);
    return AdminLinkReadStatus::ok;
}

}  // namespace admin
}  // namespace url_shortener
