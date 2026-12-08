#define BOOST_TEST_MODULE admin_analytics_service_test
#include <chrono>
#include <cstdint>
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/service/admin_analytics_service.hpp"
#include "url_shortener/analytics/aggregate_query.hpp"
#include "url_shortener/app/app_error.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp"
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

// Test type: unit (the analytics.overview service composition).
// Scenario: totals come from GetAggregateStats (real redirects) + the active
// link count; the identity/risk totals + suspicious series come from the
// (fixture) IAdminAnalyticsRepository; the redirect series is zero-filled per
// bucket; an empty DB yields a correct zero-state; the default range is the
// last 24h via the injected clock; the finest-bucket worst case (hour over 366
// days) is capped at k_max_series_points. Boundaries: both/neither from-to;
// from>to; 367-day span; zero-fill of empty buckets; worst-case series length.
// On failure first check: AdminAnalyticsService::overview in
// admin_analytics_service.cpp.

using namespace url_shortener;
using analytics::AggregateBucket;

namespace
{

std::chrono::system_clock::time_point tp(long long epoch)
{
    return std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
}

// Minimal ILinkLister returning a fixed active-link total.
struct FakeLinkLister final : public app::ILinkLister
{
    std::size_t total = 0;
    app::Result<app::LinkListPage> list(
        const app::LinkListQuery& /*query*/) const override
    {
        app::Result<app::LinkListPage> out;
        app::LinkListPage page;
        page.total = total;
        out.value = page;
        return out;
    }
};

analytics::ClickEvent event(long long at,
                            const std::string& slug,
                            std::uint16_t status)
{
    analytics::ClickEvent e;
    e.event_id = "e" + std::to_string(at) + "-" + std::to_string(status);
    e.occurred_at = tp(at);
    e.slug = slug;
    e.link_id = "lid";
    e.domain = "example.test";
    e.status_code = status;
    return e;
}

}  // namespace

BOOST_AUTO_TEST_CASE(real_totals_and_overlaid_identity_counts)
{
    storage::memory::InMemoryClickEventRepository clicks;
    clicks.InsertBatch(
        {event(100, "a", 301), event(200, "a", 302), event(300, "a", 404)});
    FakeLinkLister links;
    links.total = 7;
    storage::InMemoryAdminAnalyticsRepository identity;
    identity.setIdentityCounts(storage::IdentityCounts {5, 4, 3});
    identity.setRiskCounts(storage::RiskCounts {2, 1, 0, 0});
    identity.setSuspiciousSeries({{0, 2}});
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, links, identity, clock};
    admin::AnalyticsOverviewQuery q;
    q.from = 0;
    q.to = 2 * 86400;
    q.bucket = AggregateBucket::day;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);

    // Real redirect totals (click_events).
    BOOST_TEST(r.redirects == 3u);
    BOOST_TEST(r.successful_redirects == 2u);
    BOOST_TEST(r.failed_redirects == 1u);
    // Real active-link count.
    BOOST_TEST(r.active_url_pairs == 7u);
    // Overlaid identity/risk totals (fixture).
    BOOST_TEST(r.unique_visitor_profiles == 5u);
    BOOST_TEST(r.unique_fingerprints == 4u);
    BOOST_TEST(r.unique_ips == 3u);
    BOOST_TEST(r.suspicious_events == 2u);
    BOOST_TEST(r.bot_events == 1u);
    BOOST_TEST(r.tampering_events == 0u);
    BOOST_TEST(r.fingerprint_regeneration_attempts == 0u);
    BOOST_TEST(r.series_suspicious.size() == 1u);
    // Echoed range + bucket.
    BOOST_TEST(r.range_from == 0);
    BOOST_TEST(r.range_to == 2 * 86400);
    BOOST_TEST(r.bucket == "day");
}

BOOST_AUTO_TEST_CASE(redirect_series_is_zero_filled)
{
    storage::memory::InMemoryClickEventRepository clicks;
    clicks.InsertBatch({event(100, "a", 301)});  // only day-0 has an event
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, links, identity, clock};
    admin::AnalyticsOverviewQuery q;
    q.from = 0;
    q.to = 2 * 86400;  // inclusive -> 3 day buckets
    q.bucket = AggregateBucket::day;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);

    BOOST_REQUIRE_EQUAL(r.series_redirects.size(), 3u);
    BOOST_TEST(r.series_redirects[0].bucket_start == 0);
    BOOST_TEST(r.series_redirects[0].count == 1u);
    BOOST_TEST(r.series_redirects[1].bucket_start == 86400);
    BOOST_TEST(r.series_redirects[1].count == 0u);
    BOOST_TEST(r.series_redirects[2].bucket_start == 172800);
    BOOST_TEST(r.series_redirects[2].count == 0u);
}

BOOST_AUTO_TEST_CASE(empty_db_is_zero_state_ok)
{
    storage::memory::InMemoryClickEventRepository clicks;
    FakeLinkLister links;  // total 0
    storage::InMemoryAdminAnalyticsRepository identity;
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, links, identity, clock};
    admin::AnalyticsOverviewQuery q;
    q.from = 0;
    q.to = 86400;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_TEST(r.redirects == 0u);
    BOOST_TEST(r.successful_redirects == 0u);
    BOOST_TEST(r.failed_redirects == 0u);
    BOOST_TEST(r.active_url_pairs == 0u);
    BOOST_TEST(r.unique_visitor_profiles == 0u);
    BOOST_TEST(r.series_suspicious.empty());

    // Serialization carries every documented key.
    const std::string json = admin::AdminAnalyticsService::serialize(r);
    BOOST_TEST(json.find("\"range\"") != std::string::npos);
    BOOST_TEST(json.find("\"totals\"") != std::string::npos);
    BOOST_TEST(json.find("\"series\"") != std::string::npos);
    BOOST_TEST(json.find("\"unique_ips\":0") != std::string::npos);
    BOOST_TEST(json.find("\"bot_events\":0") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(default_range_is_last_24h)
{
    storage::memory::InMemoryClickEventRepository clicks;
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, links, identity, clock};
    admin::AnalyticsOverviewQuery q;  // no from/to
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_TEST(r.range_to == 1'000'000);
    BOOST_TEST(r.range_from == 1'000'000 - 86400);
}

BOOST_AUTO_TEST_CASE(only_one_of_from_to_is_invalid_range)
{
    storage::memory::InMemoryClickEventRepository clicks;
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    ManualClock clock {tp(1'000'000)};
    admin::AdminAnalyticsService svc {clicks, links, identity, clock};

    admin::AnalyticsOverviewQuery q;
    q.from = 10;  // to omitted
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_TEST((svc.overview(q, &r, &err)
                == admin::AnalyticsOverviewStatus::invalid_range));
}

BOOST_AUTO_TEST_CASE(span_over_366_days_is_invalid_range)
{
    storage::memory::InMemoryClickEventRepository clicks;
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    ManualClock clock {tp(1'000'000)};
    admin::AdminAnalyticsService svc {clicks, links, identity, clock};

    admin::AnalyticsOverviewQuery q;
    q.from = 0;
    q.to = 367LL * 86400;  // 367 days inclusive span
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_TEST((svc.overview(q, &r, &err)
                == admin::AnalyticsOverviewStatus::invalid_range));
}

BOOST_AUTO_TEST_CASE(tracking_available_true_is_carried_and_serialized)
{
    storage::memory::InMemoryClickEventRepository clicks;
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    identity.setTrackingAvailable(true);  // flip on via the port
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, links, identity, clock};
    // Availability is `enabled AND rows exist` (Task 06.0); the disabled
    // half is pinned by admin__41.
    svc.setTrackingEnabled(true);
    admin::AnalyticsOverviewQuery q;
    q.from = 0;
    q.to = 86400;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_TEST(r.tracking_available == true);

    const std::string json = admin::AdminAnalyticsService::serialize(r);
    // The tracking block sits after the series block, with a boolean value.
    BOOST_TEST(json.find("\"tracking\":{\"available\":true}")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(tracking_available_defaults_false_and_serializes)
{
    storage::memory::InMemoryClickEventRepository clicks;
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;  // default false
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, links, identity, clock};
    admin::AnalyticsOverviewQuery q;
    q.from = 0;
    q.to = 86400;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_TEST(r.tracking_available == false);

    const std::string json = admin::AdminAnalyticsService::serialize(r);
    BOOST_TEST(json.find("\"tracking\":{\"available\":false}")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(worst_case_hour_series_is_capped)
{
    storage::memory::InMemoryClickEventRepository clicks;
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    ManualClock clock {tp(1'000'000)};
    admin::AdminAnalyticsService svc {clicks, links, identity, clock};

    admin::AnalyticsOverviewQuery q;
    q.from = 0;
    q.to = 366LL * 86400;  // exactly the 366-day cap
    q.bucket = AggregateBucket::hour;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    BOOST_TEST(r.series_redirects.size()
               <= admin::AdminAnalyticsService::k_max_series_points);
    // 366 * 24 + 1 inclusive hour buckets.
    BOOST_TEST(r.series_redirects.size() == 8785u);
}
