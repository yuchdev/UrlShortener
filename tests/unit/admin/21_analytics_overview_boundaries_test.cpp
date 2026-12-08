#define BOOST_TEST_MODULE admin_analytics_overview_boundaries_test
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/service/admin_analytics_service.hpp"
#include "url_shortener/analytics/aggregate_query.hpp"
#include "url_shortener/app/app_error.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp"
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

// Test type: unit (the analytics.overview service: UTC bucketing, boundary
// inclusion/exclusion, zero-fill invariants, status classification, filters,
// and the non-range-scoped active-link count).
// Scenario: with events seeded at exact bucket/range boundaries through a
// ManualClock-driven service, the half-open `[from, to]` window includes the
// event at `from` and at `to` and excludes the events one second outside it;
// hour/day/week buckets align to UTC epoch-0 (week buckets start Thursday
// 00:00:00 UTC); day buckets are fixed-width across month/year/leap boundaries;
// `sum(series.redirects.count) == totals.redirects`; 3xx count as successful so
// `successful + failed == redirects` over a 301/302/307/308/404/410 mix; the
// slug and link_id filters narrow totals and series; and `active_url_pairs` is
// read from the active-link count only, independent of the query range.
// Boundaries: from, from-1, to, to+1, bucket-start, bucket-start-1; the exact
// 366-day span vs one second more; from == to; an aligned single bucket.
// On failure first check: AdminAnalyticsService::overview bucket/zero-fill loop
// and the half-open `to + 1` conversion in admin_analytics_service.cpp.

using namespace url_shortener;
using analytics::AggregateBucket;

namespace
{

constexpr long long k_day = 86400LL;
constexpr long long k_hour = 3600LL;
constexpr long long k_week = 604800LL;

std::chrono::system_clock::time_point tp(long long epoch)
{
    return std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
}

analytics::ClickEvent event(long long at,
                            const std::string& slug,
                            std::uint16_t status,
                            const std::string& link_id = "lid")
{
    analytics::ClickEvent e;
    e.event_id = slug + "-" + std::to_string(at) + "-" + std::to_string(status)
        + "-" + link_id;
    e.occurred_at = tp(at);
    e.slug = slug;
    e.link_id = link_id;
    e.domain = "example.test";
    e.status_code = status;
    return e;
}

/// A lister that returns a fixed active total and records the query it saw, so
/// a test can prove the active-link count is not scoped by the overview range.
struct CapturingLinkLister final : public app::ILinkLister
{
    std::size_t total = 0;
    mutable app::LinkListQuery last_query;
    mutable int calls = 0;

    app::Result<app::LinkListPage> list(
        const app::LinkListQuery& query) const override
    {
        last_query = query;
        ++calls;
        app::Result<app::LinkListPage> out;
        app::LinkListPage page;
        page.total = total;
        out.value = page;
        return out;
    }
};

/// Sums every bucket count in a redirect series.
std::uint64_t series_sum(
    const std::vector<admin::AnalyticsOverviewSeriesPoint>& series)
{
    std::uint64_t sum = 0;
    for (const auto& point : series) {
        sum += point.count;
    }
    return sum;
}

struct Env
{
    storage::memory::InMemoryClickEventRepository clicks;
    CapturingLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    ManualClock clock {tp(2'000'000'000)};

    admin::AdminAnalyticsService service()
    {
        return admin::AdminAnalyticsService {clicks, links, identity, clock};
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(events_at_range_and_bucket_boundaries)
{
    Env env;
    const long long from = k_day;  // 86400, inclusive
    const long long to = 3 * k_day;  // 259200, inclusive -> 3 day buckets
    env.clicks.InsertBatch({
        event(from, "a", 302),  // at `from` -> included, bucket 86400
        event(from - 1, "a", 302),  // one second before `from` -> excluded
        event(to, "a", 302),  // at `to` (inclusive) -> bucket 259200
        event(to + 1, "a", 302),  // one second after `to` -> excluded
        event(2 * k_day, "a", 302),  // exactly a bucket start -> bucket 172800
        event(2 * k_day - 1, "a", 302),  // bucket start - 1 -> previous bucket
    });

    auto svc = env.service();
    admin::AnalyticsOverviewQuery q;
    q.from = from;
    q.to = to;
    q.bucket = AggregateBucket::day;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);

    // Four of the six seeded events fall inside the inclusive window.
    BOOST_TEST(r.redirects == 4u);
    BOOST_REQUIRE_EQUAL(r.series_redirects.size(), 3u);
    BOOST_TEST(r.series_redirects[0].bucket_start == 86400);
    BOOST_TEST(r.series_redirects[0].count == 2u);  // `from` + (bucket1 - 1)
    BOOST_TEST(r.series_redirects[1].bucket_start == 172800);
    BOOST_TEST(r.series_redirects[1].count == 1u);
    BOOST_TEST(r.series_redirects[2].bucket_start == 259200);
    BOOST_TEST(r.series_redirects[2].count == 1u);  // the inclusive `to` event
    // Zero-fill invariant: the series sums to the real redirect total.
    BOOST_TEST(series_sum(r.series_redirects) == r.redirects);
}

BOOST_AUTO_TEST_CASE(hour_day_week_buckets_align_to_utc_epoch)
{
    Env env;
    // A Wednesday 12:34:56 UTC (2024-01-03T12:34:56Z) so no component is
    // already aligned; the service must snap each bucket start back to UTC
    // epoch-0.
    const long long from = 1704285296LL;
    const long long to = from + 20 * k_day;

    auto svc = env.service();
    for (AggregateBucket bucket :
         {AggregateBucket::hour, AggregateBucket::day, AggregateBucket::week})
    {
        admin::AnalyticsOverviewQuery q;
        q.from = from;
        q.to = to;
        q.bucket = bucket;
        admin::AnalyticsOverviewResult r;
        std::string err;
        BOOST_REQUIRE(svc.overview(q, &r, &err)
                      == admin::AnalyticsOverviewStatus::ok);
        BOOST_REQUIRE(!r.series_redirects.empty());
        const long long first = r.series_redirects.front().bucket_start;
        const long long width = bucket == AggregateBucket::hour
            ? k_hour
            : (bucket == AggregateBucket::day ? k_day : k_week);
        // Every bucket start is aligned to the fixed UTC width.
        for (const auto& point : r.series_redirects) {
            BOOST_TEST(point.bucket_start % width == 0);
        }
        // The first bucket is the aligned floor of `from`.
        BOOST_TEST(first == (from / width) * width);
        if (bucket == AggregateBucket::week) {
            // Pinned contract (frontend-visible): a week bucket starts on
            // Thursday 00:00:00 UTC, because epoch 0 (1970-01-01) is a Thursday
            // and the width is a whole number of weeks from it. Days-from-epoch
            // divisible by 7 == same weekday as epoch == Thursday.
            BOOST_TEST((first / k_day) % 7 == 0);
        }
    }
}

BOOST_AUTO_TEST_CASE(
    day_buckets_are_fixed_width_across_leap_and_year_boundaries)
{
    Env env;
    // Leap window: 2024-02-28, 2024-02-29 (leap day), 2024-03-01 (UTC
    // midnights).
    const long long feb28 = 1709078400LL;
    const long long feb29 = feb28 + k_day;
    const long long mar01 = feb29 + k_day;
    env.clicks.InsertBatch({event(feb28, "a", 302),
                            event(feb29, "a", 302),
                            event(mar01, "a", 302)});

    auto svc = env.service();
    admin::AnalyticsOverviewQuery q;
    q.from = feb28;
    q.to = mar01;
    q.bucket = AggregateBucket::day;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_REQUIRE_EQUAL(r.series_redirects.size(), 3u);
    BOOST_TEST(r.series_redirects[0].bucket_start == feb28);
    BOOST_TEST(r.series_redirects[1].bucket_start == feb29);  // leap day
    BOOST_TEST(r.series_redirects[2].bucket_start == mar01);
    for (const auto& point : r.series_redirects) {
        BOOST_TEST(point.count == 1u);
    }

    // Year boundary: 2024-12-31 -> 2025-01-01 is just two adjacent 86400
    // buckets.
    Env year;
    const long long dec31 = 1735603200LL;
    const long long jan01 = dec31 + k_day;
    year.clicks.InsertBatch({event(dec31, "a", 302), event(jan01, "a", 302)});
    auto ysvc = year.service();
    admin::AnalyticsOverviewQuery yq;
    yq.from = dec31;
    yq.to = jan01;
    yq.bucket = AggregateBucket::day;
    admin::AnalyticsOverviewResult yr;
    BOOST_REQUIRE(ysvc.overview(yq, &yr, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_REQUIRE_EQUAL(yr.series_redirects.size(), 2u);
    BOOST_TEST(yr.series_redirects[0].bucket_start == dec31);
    BOOST_TEST(yr.series_redirects[1].bucket_start == jan01);
}

BOOST_AUTO_TEST_CASE(from_equals_to_is_a_single_bucket)
{
    Env env;
    const long long at = 2 * k_day;  // aligned to a day boundary
    env.clicks.InsertBatch({event(at, "a", 302)});
    auto svc = env.service();
    admin::AnalyticsOverviewQuery q;
    q.from = at;
    q.to = at;  // zero-length inclusive window
    q.bucket = AggregateBucket::day;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_TEST(r.range_from == at);
    BOOST_TEST(r.range_to == at);
    BOOST_REQUIRE_EQUAL(r.series_redirects.size(), 1u);
    BOOST_TEST(r.series_redirects[0].bucket_start == at);
    BOOST_TEST(r.series_redirects[0].count == 1u);
    BOOST_TEST(r.redirects == 1u);
}

BOOST_AUTO_TEST_CASE(exact_366_day_span_accepted_one_second_more_rejected)
{
    Env env;
    auto svc = env.service();
    for (AggregateBucket bucket :
         {AggregateBucket::hour, AggregateBucket::day, AggregateBucket::week})
    {
        admin::AnalyticsOverviewQuery ok_q;
        ok_q.from = 0;
        ok_q.to =
            admin::AdminAnalyticsService::k_max_span_seconds;  // exactly 366d
        ok_q.bucket = bucket;
        admin::AnalyticsOverviewResult ok_r;
        std::string err;
        BOOST_TEST((svc.overview(ok_q, &ok_r, &err)
                    == admin::AnalyticsOverviewStatus::ok));

        admin::AnalyticsOverviewQuery bad_q = ok_q;
        bad_q.to = admin::AdminAnalyticsService::k_max_span_seconds + 1;
        admin::AnalyticsOverviewResult bad_r;
        BOOST_TEST((svc.overview(bad_q, &bad_r, &err)
                    == admin::AnalyticsOverviewStatus::invalid_range));
    }
}

BOOST_AUTO_TEST_CASE(status_mix_successful_plus_failed_equals_redirects)
{
    Env env;
    const long long base = k_day;
    env.clicks.InsertBatch({
        event(base + 1, "a", 301),
        event(base + 2, "a", 302),
        event(base + 3, "a", 307),
        event(base + 4, "a", 308),  // four 3xx success
        event(base + 5, "a", 404),
        event(base + 6, "a", 410),  // two failures
    });
    auto svc = env.service();
    admin::AnalyticsOverviewQuery q;
    q.from = base;
    q.to = base + k_day;
    q.bucket = AggregateBucket::day;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_TEST(r.redirects == 6u);
    BOOST_TEST(r.successful_redirects == 4u);
    BOOST_TEST(r.failed_redirects == 2u);
    BOOST_TEST(r.successful_redirects + r.failed_redirects == r.redirects);
    BOOST_TEST(series_sum(r.series_redirects) == r.redirects);
}

BOOST_AUTO_TEST_CASE(slug_and_link_id_filters_narrow_totals_and_series)
{
    Env env;
    const long long base = k_day;
    env.clicks.InsertBatch({
        event(base + 1, "a", 302, "lid-a"),
        event(base + 2, "a", 302, "lid-a"),
        event(base + 3, "b", 302, "lid-b"),
        event(base + 4, "b", 302, "lid-b"),
        event(base + 5, "b", 302, "lid-b"),
    });
    auto svc = env.service();

    auto run = [&](const std::string& slug,
                   const std::string& link_id) -> std::uint64_t
    {
        admin::AnalyticsOverviewQuery q;
        q.from = base;
        q.to = base + k_day;
        q.bucket = AggregateBucket::day;
        q.slug = slug;
        q.link_id = link_id;
        admin::AnalyticsOverviewResult r;
        std::string err;
        BOOST_REQUIRE(svc.overview(q, &r, &err)
                      == admin::AnalyticsOverviewStatus::ok);
        BOOST_TEST(series_sum(r.series_redirects) == r.redirects);
        return r.redirects;
    };

    BOOST_TEST(run("", "") == 5u);  // unfiltered
    BOOST_TEST(run("a", "") == 2u);  // slug narrows
    BOOST_TEST(run("b", "") == 3u);  // slug narrows
    BOOST_TEST(run("", "lid-b") == 3u);  // link_id narrows
    BOOST_TEST(run("a", "lid-b") == 0u);  // both constraints -> none match
}

BOOST_AUTO_TEST_CASE(active_url_pairs_is_not_range_scoped)
{
    Env env;
    env.links.total = 9;  // nine active links, regardless of the overview range

    auto svc = env.service();

    auto active_for = [&](long long from, long long to) -> std::uint64_t
    {
        admin::AnalyticsOverviewQuery q;
        q.from = from;
        q.to = to;
        q.bucket = AggregateBucket::day;
        admin::AnalyticsOverviewResult r;
        std::string err;
        BOOST_REQUIRE(svc.overview(q, &r, &err)
                      == admin::AnalyticsOverviewStatus::ok);
        return r.active_url_pairs;
    };

    // A one-second window and a wide window report the same active count.
    BOOST_TEST(active_for(1000, 1000) == 9u);
    BOOST_TEST(active_for(0, 30 * k_day) == 9u);
    // The lister is always queried for active links only (never a time range —
    // LinkListQuery carries no range), proving the count is not range-scoped.
    BOOST_TEST((env.links.last_query.status == app::list_status::active));
    BOOST_TEST(env.links.calls == 2);
}
