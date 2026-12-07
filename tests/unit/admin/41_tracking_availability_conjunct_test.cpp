// admin__41 - `tracking.available` enabled-conjunct (Task 06.0 subtask 06;
// ADR 0004 §10 ruling 7).
//
// Type: unit. Scenario: AdminAnalyticsService reports
// tracking.available = (--fingerprint-tracking-enabled) AND
// (IAdminAnalyticsRepository::isTrackingAvailable). Boundaries: disabled + rows
// present -> false; enabled + no rows -> false; enabled + rows -> true. On
// failure first check: setTrackingEnabled + the conjunct in
// AdminAnalyticsService::overview / read_tracking_available.

#define BOOST_TEST_MODULE TrackingAvailabilityConjunct
#include <chrono>
#include <string>

#include <boost/test/unit_test.hpp>

#include <url_shortener/admin/service/admin_analytics_service.hpp>
#include <url_shortener/analytics/aggregate_query.hpp>
#include <url_shortener/app/app_error.hpp>
#include <url_shortener/app/link_lister.hpp>
#include <url_shortener/core/clock.hpp>
#include <url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp>
#include <url_shortener/storage/memory/in_memory_click_event_repository.hpp>

using namespace url_shortener;

namespace
{

struct FakeLinkLister final : public app::ILinkLister
{
    app::Result<app::LinkListPage> list(
        const app::LinkListQuery&) const override
    {
        app::Result<app::LinkListPage> out;
        out.value = app::LinkListPage {};
        return out;
    }
};

bool overviewAvailable(bool enabled, bool rows_present)
{
    storage::memory::InMemoryClickEventRepository clicks;
    FakeLinkLister links;
    storage::InMemoryAdminAnalyticsRepository identity;
    identity.setTrackingAvailable(rows_present);
    ManualClock clock {std::chrono::system_clock::time_point {
        std::chrono::seconds(1'000'000)}};

    admin::AdminAnalyticsService svc {clicks, links, identity, clock};
    svc.setTrackingEnabled(enabled);

    admin::AnalyticsOverviewQuery q;
    q.from = 0;
    q.to = 86400;
    q.bucket = analytics::AggregateBucket::day;
    admin::AnalyticsOverviewResult r;
    std::string err;
    BOOST_REQUIRE(svc.overview(q, &r, &err)
                  == admin::AnalyticsOverviewStatus::ok);
    return r.tracking_available;
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_availability_conjunct)

BOOST_AUTO_TEST_CASE(disabled_is_unavailable_even_with_rows)
{
    BOOST_TEST(overviewAvailable(/*enabled=*/false, /*rows_present=*/true)
               == false);
}

BOOST_AUTO_TEST_CASE(enabled_without_rows_is_unavailable)
{
    BOOST_TEST(overviewAvailable(/*enabled=*/true, /*rows_present=*/false)
               == false);
}

BOOST_AUTO_TEST_CASE(enabled_with_rows_is_available)
{
    BOOST_TEST(overviewAvailable(/*enabled=*/true, /*rows_present=*/true)
               == true);
}

BOOST_AUTO_TEST_SUITE_END()
