#define BOOST_TEST_MODULE admin_link_analytics_service_test
#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <string>
#include <vector>

#include "../app/app_test_fakes.hpp"
#include "url_shortener/admin/service/admin_analytics_service.hpp"
#include "url_shortener/analytics/click_event.hpp"
#include "url_shortener/app/app_error.hpp"
#include "url_shortener/app/link_command_service.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/types.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp"
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

// Test type: unit (the per-link analytics service methods, Task 04.0/02).
// Scenario: analytics.links enriches a lister page with one batched per-slug
//   read (no N+1); analytics.link resolves url/status via the link store and is
//   not_found for an unknown slug; analytics.link_events scopes by EXACT slug
//   (T-158), omits client_id_hash (T-159), and round-trips a hostile user_agent
//   (T-160); analytics.link_timeseries zero-fills; suspicious_pct is a 0..100
//   percentage; the tracking flag is top-level.
// Boundaries: substring-slug isolation; unknown slug; zero vs non-zero risk;
//   control bytes / </script> in user_agent; empty events.
// On failure first check: AdminAnalyticsService per-link methods in
//   admin_analytics_service.cpp.

using namespace url_shortener;
using analytics::AggregateBucket;

namespace
{

std::chrono::system_clock::time_point tp(long long epoch)
{
    return std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
}

// Lister returning a configured page of LinkView items (for analytics.links).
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

app::LinkView makeView(const std::string& slug, const std::string& url,
                       std::uint64_t redirects)
{
    app::LinkView v;
    v.slug = slug;
    v.target_url = url;
    v.created_at = "2026-01-01T00:00:00Z";
    v.updated_at = "2026-01-02T00:00:00Z";
    v.stats.total_redirects = redirects;
    v.stats.last_accessed_at = std::string("2026-01-03T00:00:00Z");
    v.status = LinkStatus::active;
    return v;
}

analytics::ClickEvent event(long long at, const std::string& slug,
                            std::uint16_t status, const std::string& domain,
                            const std::string& ua)
{
    analytics::ClickEvent e;
    e.event_id = "e-" + slug + "-" + std::to_string(at);
    e.occurred_at = tp(at);
    e.slug = slug;
    e.link_id = "lid-" + slug;
    e.domain = domain;
    e.status_code = status;
    e.user_agent = ua;
    e.referrer = "https://ref.test/";
    e.client_id_hash = "HASH_MUST_NOT_LEAK";
    return e;
}

analytics::ClickEvent eventRef(long long at, const std::string& slug,
                               const std::string& referrer)
{
    analytics::ClickEvent e;
    e.event_id = "e-" + slug + "-" + std::to_string(at);
    e.occurred_at = tp(at);
    e.slug = slug;
    e.link_id = "lid-" + slug;
    e.domain = "d.test";
    e.status_code = 301;
    e.referrer = referrer;
    e.client_id_hash = "HASH_MUST_NOT_LEAK";
    return e;
}

// Seeds a link into a FakeLinkStore so GetLink/lookupLinkExists succeeds.
void seedLink(test_fakes::FakeLinkStore& store, const std::string& slug)
{
    Link link;
    link.id = "id-" + slug;
    link.slug = slug;
    link.target_url = "https://example.test/" + slug;
    link.created_at = "2026-01-01T00:00:00Z";
    link.updated_at = "2026-01-02T00:00:00Z";
    link.enabled = true;
    store.seed(link);
}

}  // namespace

BOOST_AUTO_TEST_CASE(links_list_enriches_rows_and_carries_tracking_flag)
{
    storage::memory::InMemoryClickEventRepository clicks;
    ConfigurableLister lister;
    lister.page.items = {makeView("ab", "https://a.test/", 10),
                         makeView("abc", "https://b.test/", 3)};
    lister.page.total = 2;
    storage::InMemoryAdminAnalyticsRepository identity;
    std::map<std::string, storage::SlugIdentityCounts> counts;
    counts["ab"] = storage::SlugIdentityCounts {5, 4, 3, 10, 1};
    identity.setSlugCounts(counts);
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock};
    admin::AdminLinksListQuery q;
    q.limit = 50;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linksList(q, &json, &err)
                  == admin::AdminLinkReadStatus::ok);

    BOOST_TEST(json.find("\"slug\":\"ab\"") != std::string::npos);
    BOOST_TEST(json.find("\"slug\":\"abc\"") != std::string::npos);
    BOOST_TEST(json.find("\"redirects\":10") != std::string::npos);
    BOOST_TEST(json.find("\"unique_visitors\":5") != std::string::npos);
    BOOST_TEST(json.find("\"unique_fingerprints\":3") != std::string::npos);
    // suspicious_pct = 1/10 = 10 (percent, whole).
    BOOST_TEST(json.find("\"suspicious_pct\":10") != std::string::npos);
    // abc has no fixture counts -> all zero, suspicious_pct 0.
    BOOST_TEST(json.find("\"tracking\":{\"available\":false}")
               != std::string::npos);
    BOOST_TEST(json.find("\"total\":2") != std::string::npos);
    // client_id_hash never appears.
    BOOST_TEST(json.find("client_id_hash") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(link_detail_unknown_slug_is_not_found)
{
    storage::memory::InMemoryClickEventRepository clicks;
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkRangeQuery q;
    q.slug = "missing";
    std::string json;
    std::string err;
    BOOST_TEST((svc.linkDetail(q, &json, &err)
                == admin::AdminLinkReadStatus::not_found));
}

BOOST_AUTO_TEST_CASE(link_detail_returns_real_fields_for_seeded_link)
{
    storage::memory::InMemoryClickEventRepository clicks;
    clicks.InsertBatch({event(100, "ab", 301, "a.test", "UA"),
                        event(200, "ab", 404, "a.test", "UA")});
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    std::map<std::string, storage::SlugIdentityCounts> counts;
    counts["ab"] = storage::SlugIdentityCounts {2, 2, 2, 4, 1};
    identity.setSlugCounts(counts);
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkRangeQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 86400;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkDetail(q, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    BOOST_TEST(json.find("\"slug\":\"ab\"") != std::string::npos);
    BOOST_TEST(json.find("\"status\":\"active\"") != std::string::npos);
    BOOST_TEST(json.find("\"redirects\":2") != std::string::npos);
    // suspicious_pct = 1/4 = 25 (percent, whole).
    BOOST_TEST(json.find("\"suspicious_pct\":25") != std::string::npos);
    BOOST_TEST(json.find("\"tracking\":{\"available\":false}")
               != std::string::npos);
    BOOST_TEST(json.find("client_id_hash") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(link_events_exact_slug_isolation_and_no_hash)
{
    storage::memory::InMemoryClickEventRepository clicks;
    // Seed events for `ab`, `abc` (slug substring), and `x` whose DOMAIN
    // contains `ab`. Only `ab`'s events must appear.
    clicks.InsertBatch({
        event(300, "ab", 301, "a.test", "Mozilla"),
        event(100, "ab", 302, "a.test", "Mozilla"),
        event(150, "abc", 301, "c.test", "Other"),
        event(160, "x", 301, "ab.test", "Other"),
    });
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkEventsQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 100000;  // cover the seeded epochs (100..300)
    q.limit = 50;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkEvents(q, &json, &err)
                  == admin::AdminLinkReadStatus::ok);

    // Only the two `ab` events; total is 2 (no cross-match with abc / ab.test).
    BOOST_TEST(json.find("\"total\":2") != std::string::npos);
    BOOST_TEST(json.find("e-abc-150") == std::string::npos);
    BOOST_TEST(json.find("e-x-160") == std::string::npos);
    BOOST_TEST(json.find("e-ab-300") != std::string::npos);
    // Newest-first: e-ab-300 precedes e-ab-100.
    BOOST_TEST(json.find("e-ab-300") < json.find("e-ab-100"));
    // Exact key set: no client_id_hash, no link_id, no slug key.
    BOOST_TEST(json.find("client_id_hash") == std::string::npos);
    BOOST_TEST(json.find("link_id") == std::string::npos);
    BOOST_TEST(json.find("\"slug\"") == std::string::npos);
    BOOST_TEST(json.find("\"event_id\"") != std::string::npos);
    BOOST_TEST(json.find("\"occurred_at\"") != std::string::npos);
    BOOST_TEST(json.find("\"user_agent\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(link_events_hostile_user_agent_round_trips_as_json)
{
    storage::memory::InMemoryClickEventRepository clicks;
    const std::string hostile =
        std::string("</script><img src=x onerror=alert(1)>\x01\"quote");
    clicks.InsertBatch({event(100, "ab", 301, "a.test", hostile)});
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkEventsQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 100000;  // cover the seeded epoch (100)
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkEvents(q, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    // The quote is escaped (valid JSON string) and the markup survives as text;
    // the control byte is STRIPPED on output (defect 3), so it never appears -
    // neither raw nor \u-escaped.
    BOOST_TEST(json.find("\\\"quote") != std::string::npos);
    BOOST_TEST(json.find("\\u0001") == std::string::npos);
    BOOST_TEST(json.find("onerror=alert(1)") != std::string::npos);  // as text
}

BOOST_AUTO_TEST_CASE(link_events_status_code_out_of_range_is_invalid)
{
    storage::memory::InMemoryClickEventRepository clicks;
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkEventsQuery q;
    q.slug = "ab";
    q.status_code = 99;  // below 100
    std::string json;
    std::string err;
    BOOST_TEST((svc.linkEvents(q, &json, &err)
                == admin::AdminLinkReadStatus::invalid_range));
}

BOOST_AUTO_TEST_CASE(link_timeseries_zero_fills_and_404_unknown_slug)
{
    storage::memory::InMemoryClickEventRepository clicks;
    clicks.InsertBatch({event(100, "ab", 301, "a.test", "UA")});
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkRangeQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 2 * 86400;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkTimeseries(q, AggregateBucket::day, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    BOOST_TEST(json.find("\"buckets\":[") != std::string::npos);
    // 3 day buckets (inclusive); first has count 1, rest 0.
    BOOST_TEST(json.find("\"count\":1") != std::string::npos);
    BOOST_TEST(json.find("\"count\":0") != std::string::npos);

    admin::AdminLinkRangeQuery missing;
    missing.slug = "nope";
    std::string j2;
    BOOST_TEST((svc.linkTimeseries(missing, AggregateBucket::day, &j2, &err)
                == admin::AdminLinkReadStatus::not_found));
}

BOOST_AUTO_TEST_CASE(link_referrers_real_counts_from_click_events)
{
    storage::memory::InMemoryClickEventRepository clicks;
    const std::string hostile = "</script><img onerror=alert(1)>\x01\"q";
    clicks.InsertBatch({
        eventRef(100, "ab", "https://a.test/"),
        eventRef(101, "ab", "https://a.test/"),
        eventRef(102, "ab", "https://a.test/"),  // a.test x3
        eventRef(103, "ab", ""),                 // empty x2
        eventRef(104, "ab", ""),
        eventRef(105, "ab", "https://x.test/"),  // x.test x2
        eventRef(106, "ab", "https://x.test/"),
        eventRef(107, "ab", "https://y.test/"),  // y.test x2
        eventRef(108, "ab", "https://y.test/"),
        eventRef(109, "ab", hostile),            // hostile x1
        eventRef(110, "abc", "https://a.test/"), // substring slug: NOT counted
    });
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkRangeQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 100000;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkReferrers(q, 0, 50, &json, &err)
                  == admin::AdminLinkReadStatus::ok);

    // 4 distinct referrer groups now (origin-only reduction, ruling c): "",
    // a.test, x.test, y.test. The hostile NON-URL referrer reduces to the empty
    // string and joins the "" group; abc's a.test is a different slug and is not
    // counted (a.test stays 3).
    BOOST_TEST(json.find("\"total\":4") != std::string::npos);
    BOOST_TEST(json.find("\"truncated\":false") != std::string::npos);
    // a.test with count 3.
    BOOST_TEST(json.find("{\"referrer\":\"https://a.test\",\"count\":3}")
               != std::string::npos);
    // The empty group now holds the two empty referrers plus the dropped hostile
    // one (2 + 1 = 3).
    BOOST_TEST(json.find("{\"referrer\":\"\",\"count\":3}") != std::string::npos);
    // Tie-break order among count==2: x.test < y.test (origin-only).
    BOOST_TEST(json.find("\"https://x.test\"") < json.find("\"https://y.test\""));
    // The count-3 groups ("" and a.test) precede the count-2 groups.
    BOOST_TEST(json.find("\"\",\"count\":3") < json.find("\"https://x.test\""));
    // The hostile non-URL referrer is DROPPED entirely (origin-only), so neither
    // its text nor its control byte survives; no client_id_hash anywhere.
    BOOST_TEST(json.find("onerror") == std::string::npos);
    BOOST_TEST(json.find("\\u0001") == std::string::npos);
    BOOST_TEST(json.find("client_id_hash") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(link_referrers_paging_and_range_boundary)
{
    storage::memory::InMemoryClickEventRepository clicks;
    clicks.InsertBatch({
        eventRef(100, "ab", "https://a.test/"),
        eventRef(101, "ab", "https://b.test/"),
        eventRef(200000, "ab", "https://out.test/"),  // outside [0,100000]
    });
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkRangeQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 100000;  // inclusive; excludes the epoch-200000 event
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkReferrers(q, 1, 1, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    // Only a.test and b.test in range; out.test excluded. total 2.
    BOOST_TEST(json.find("\"total\":2") != std::string::npos);
    BOOST_TEST(json.find("out.test") == std::string::npos);
    // offset 1, limit 1 -> second row only (b.test, count-equal, referrer asc).
    BOOST_TEST(json.find("https://b.test") != std::string::npos);
    BOOST_TEST(json.find("https://a.test") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(link_referrers_truncated_when_event_bound_hit)
{
    storage::memory::InMemoryClickEventRepository clicks;
    clicks.InsertBatch({
        eventRef(100, "ab", "https://a.test/"),
        eventRef(101, "ab", "https://a.test/"),
        eventRef(102, "ab", "https://b.test/"),
        eventRef(103, "ab", "https://c.test/"),
    });
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkRangeQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 100000;
    std::string json;
    std::string err;
    // Small injectable scan bound of 2 events -> only the 2 newest scanned.
    BOOST_REQUIRE(svc.linkReferrers(q, 0, 50, &json, &err, 2)
                  == admin::AdminLinkReadStatus::ok);
    BOOST_TEST(json.find("\"truncated\":true") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(link_visitors_empty_page_with_tracking_flag)
{
    storage::memory::InMemoryClickEventRepository clicks;
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkVisitors("ab", 0, 50, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    BOOST_TEST(json.find("\"items\":[]") != std::string::npos);
    BOOST_TEST(json.find("\"total\":0") != std::string::npos);
    BOOST_TEST(json.find("\"tracking\":{\"available\":false}")
               != std::string::npos);
}

// [Unit][Admin] Defect 3: a credentialed referrer stored on an event is
// REDUCED on the link_events output to scheme+host+path - no userinfo, no
// query string, no fragment.
BOOST_AUTO_TEST_CASE(link_events_referrer_reduced_on_output)
{
    storage::memory::InMemoryClickEventRepository clicks;
    clicks.InsertBatch(
        {eventRef(100, "ab", "https://user:pw@cred.example/p?token=abc#frag")});
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkEventsQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 100000;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkEvents(q, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    BOOST_TEST(json.find("\"referrer\":\"https://cred.example\"")
               != std::string::npos);
    BOOST_TEST(json.find("user:pw") == std::string::npos);
    BOOST_TEST(json.find("token=abc") == std::string::npos);
    BOOST_TEST(json.find("frag") == std::string::npos);
}

// [Unit][Admin] Defect 3: the referrer breakdown groups by the REDUCED value,
// so two query-string variants of one path merge into a single row, and a
// credentialed/fragment referrer is never surfaced verbatim.
BOOST_AUTO_TEST_CASE(link_referrers_group_by_reduced_value)
{
    storage::memory::InMemoryClickEventRepository clicks;
    clicks.InsertBatch({
        eventRef(100, "ab", "https://cred.example/p?a=1"),
        eventRef(101, "ab", "https://cred.example/p?a=2"),
        eventRef(102, "ab", "https://user:pw@cred.example/p#frag"),
    });
    ConfigurableLister lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    seedLink(store, "ab");
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {clicks, lister, identity, clock,
                                      &link_service};
    admin::AdminLinkRangeQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 100000;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkReferrers(q, 0, 50, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    // All three events collapse to one reduced group with count 3.
    BOOST_TEST(json.find("\"total\":1") != std::string::npos);
    BOOST_TEST(json.find("{\"referrer\":\"https://cred.example\",\"count\":3}")
               != std::string::npos);
    BOOST_TEST(json.find("user:pw") == std::string::npos);
    BOOST_TEST(json.find("a=1") == std::string::npos);
    BOOST_TEST(json.find("frag") == std::string::npos);
}
