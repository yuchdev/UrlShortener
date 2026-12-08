#define BOOST_TEST_MODULE admin_links_no_n_plus_one_test
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/service/admin_analytics_service.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/storage/i_admin_analytics_repository.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp"
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

// Test type: unit (analytics.links batched identity enrichment, T-154).
// Scenario: linksList enriches a whole page of rows with per-slug identity
// counts through EXACTLY ONE perSlugCounts call, regardless of page size — the
// single-batch property that keeps the list route off an N+1 path. A counting
// spy wrapping the in-memory adapter records the call count, which stays 1 for
// a 2-row and a 10-row page, and the per-slug read is passed every slug on the
// page in that single call.
// Boundaries: page size 2 vs 10; the batch always sees every slug once.
// On failure first check: AdminAnalyticsService::linksList in
// admin_analytics_service.cpp (the single perSlugCounts call site).

using namespace url_shortener;

namespace
{

std::chrono::system_clock::time_point tp(long long epoch)
{
    return std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
}

struct ConfigurableLister final : public app::ILinkLister
{
    app::LinkListPage page;
    app::Result<app::LinkListPage> list(
        const app::LinkListQuery& /*query*/) const override
    {
        app::Result<app::LinkListPage> out;
        out.value = page;
        return out;
    }
};

app::LinkView makeView(const std::string& slug)
{
    app::LinkView v;
    v.slug = slug;
    v.target_url = "https://a.test/" + slug;
    v.created_at = "2026-01-01T00:00:00Z";
    v.updated_at = "2026-01-02T00:00:00Z";
    v.stats.total_redirects = 1;
    v.status = LinkStatus::active;
    return v;
}

/// Counts perSlugCounts invocations and records the slug set of the last call.
class CountingAnalyticsRepository final
    : public storage::IAdminAnalyticsRepository
{
public:
    int per_slug_calls = 0;
    std::vector<std::string> last_slugs;

    bool distinctIdentityCounts(const storage::AnalyticsRange& r,
                                storage::IdentityCounts* o,
                                std::string* e) override
    {
        return inner_.distinctIdentityCounts(r, o, e);
    }
    bool riskCounts(const storage::AnalyticsRange& r,
                    storage::RiskCounts* o,
                    std::string* e) override
    {
        return inner_.riskCounts(r, o, e);
    }
    bool suspiciousSeries(const storage::AnalyticsRange& r,
                          storage::AnalyticsBucket b,
                          std::vector<storage::AnalyticsSeriesPoint>* o,
                          std::string* e) override
    {
        return inner_.suspiciousSeries(r, b, o, e);
    }
    bool isTrackingAvailable(bool* o, std::string* e) override
    {
        return inner_.isTrackingAvailable(o, e);
    }
    bool perSlugCounts(const storage::AnalyticsRange& r,
                       const std::vector<std::string>& slugs,
                       std::map<std::string, storage::SlugIdentityCounts>* o,
                       std::string* e) override
    {
        ++per_slug_calls;
        last_slugs = slugs;
        return inner_.perSlugCounts(r, slugs, o, e);
    }
    bool linkVisitors(const storage::AnalyticsRange& r,
                      std::size_t off,
                      std::size_t lim,
                      storage::VisitorPage* o,
                      std::string* e) override
    {
        return inner_.linkVisitors(r, off, lim, o, e);
    }

private:
    storage::InMemoryAdminAnalyticsRepository inner_;
};

std::string runWithPage(std::size_t rows,
                        int* calls,
                        std::vector<std::string>* slugs)
{
    storage::memory::InMemoryClickEventRepository clicks;
    ConfigurableLister lister;
    for (std::size_t i = 0; i < rows; ++i) {
        lister.page.items.push_back(makeView("slug" + std::to_string(i)));
    }
    lister.page.total = rows;
    CountingAnalyticsRepository identity;
    ManualClock clock {tp(1'000'000)};
    admin::AdminAnalyticsService svc {clicks, lister, identity, clock};
    admin::AdminLinksListQuery q;
    q.limit = 100;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linksList(q, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    *calls = identity.per_slug_calls;
    *slugs = identity.last_slugs;
    return json;
}

}  // namespace

BOOST_AUTO_TEST_CASE(per_slug_counts_called_once_for_a_small_page)
{
    int calls = 0;
    std::vector<std::string> slugs;
    runWithPage(2, &calls, &slugs);
    BOOST_TEST(calls == 1);
    BOOST_TEST(slugs.size() == 2U);
}

BOOST_AUTO_TEST_CASE(per_slug_counts_still_called_once_for_a_large_page)
{
    int calls = 0;
    std::vector<std::string> slugs;
    runWithPage(10, &calls, &slugs);
    // The call count is independent of page size (no N+1).
    BOOST_TEST(calls == 1);
    BOOST_TEST(slugs.size() == 10U);
}
