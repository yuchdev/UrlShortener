#define BOOST_TEST_MODULE admin_analytics_service_guards_test
#include <boost/test/unit_test.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "url_shortener/admin/service/admin_analytics_service.hpp"
#include "url_shortener/analytics/aggregate_query.hpp"
#include "url_shortener/analytics/aggregate_stats.hpp"
#include "url_shortener/analytics/i_click_event_repository.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp"

// Test type: unit (AdminAnalyticsService arithmetic guards).
// Scenario: (1) the failed-redirects underflow guard clamps to 0 when a click
// repository reports successful_redirects > total_attempts (never a wrapped
// huge value); (2) the far-future epoch upper bound is enforced at the service
// (command) level: an epoch at k_max_epoch_seconds is accepted and one second
// above is invalid_range, at the bound where `to + 1` would otherwise be
// computed.
// Boundaries: successful == total + 1; epoch == k_max_epoch_seconds vs + 1.
// On failure first check: the `failed_redirects` ternary and the
// k_max_epoch_seconds check in admin_analytics_service.cpp.

using namespace url_shortener;
using analytics::AggregateBucket;

namespace
{

std::chrono::system_clock::time_point tp(long long epoch)
{
    return std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
}

// A click-event repository fake whose GetAggregateStats returns a fixed,
// deliberately inconsistent AggregateStats (successful > total), so the
// service's underflow guard is exercised directly.
struct FakeClickRepo final : public analytics::IClickEventRepository
{
    analytics::AggregateStats stats;

    bool InsertBatch(const std::vector<analytics::ClickEvent>& /*events*/,
                     analytics::AnalyticsError* /*error*/ = nullptr) override
    {
        return true;
    }

    bool GetAggregateStats(const analytics::AggregateQuery& /*query*/,
                           analytics::AggregateStats* out,
                           analytics::AnalyticsError* /*error*/ = nullptr) override
    {
        if (out == nullptr) {
            return false;
        }
        *out = stats;
        return true;
    }

    bool DeleteOlderThan(analytics::Timestamp /*cutoff*/,
                         analytics::AnalyticsError* /*error*/ = nullptr) override
    {
        return true;
    }
};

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

}  // namespace

BOOST_AUTO_TEST_CASE(failed_redirects_underflow_is_clamped_to_zero)
{
    FakeClickRepo clicks;
    // Inconsistent: more successes than total attempts. The guard must yield
    // failed == 0, never total - successful wrapped around unsigned.
    clicks.stats.total_attempts = 3;
    clicks.stats.successful_redirects = 10;
    FakeLinkLister links;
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
    BOOST_TEST(r.redirects == 3u);
    BOOST_TEST(r.successful_redirects == 10u);
    BOOST_TEST(r.failed_redirects == 0u);  // clamped, never a wrapped value
}

BOOST_AUTO_TEST_CASE(epoch_at_upper_bound_is_accepted_one_above_is_rejected)
{
    FakeClickRepo clicks;  // empty stats
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    ManualClock clock {tp(1'000'000)};
    admin::AdminAnalyticsService svc {clicks, links, identity, clock};

    // At the bound: from == to == k_max_epoch_seconds (a single zero-length
    // window) is accepted, exercising the `to + 1` conversion at the cap.
    admin::AnalyticsOverviewQuery at_bound;
    at_bound.from = admin::AdminAnalyticsService::k_max_epoch_seconds;
    at_bound.to = admin::AdminAnalyticsService::k_max_epoch_seconds;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_TEST((svc.overview(at_bound, &r, &err)
                == admin::AnalyticsOverviewStatus::ok));

    // One above the bound: rejected as invalid_range (before any `to + 1`).
    admin::AnalyticsOverviewQuery above;
    above.from = admin::AdminAnalyticsService::k_max_epoch_seconds;
    above.to = admin::AdminAnalyticsService::k_max_epoch_seconds + 1;
    admin::AnalyticsOverviewResult r2;
    BOOST_TEST((svc.overview(above, &r2, &err)
                == admin::AnalyticsOverviewStatus::invalid_range));
}
