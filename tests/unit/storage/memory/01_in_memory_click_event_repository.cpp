#define BOOST_TEST_MODULE InMemoryClickEventRepositoryBasic
#include <cstdint>

#include <boost/test/unit_test.hpp>
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"
using namespace url_shortener;
BOOST_AUTO_TEST_CASE(insert_aggregate_unknown_slug){
    storage::memory::InMemoryClickEventRepository repo;
    analytics::ClickEvent a; a.slug="abc"; a.link_id="id1"; a.domain="sho.rt"; a.status_code=302; a.occurred_at=std::chrono::system_clock::time_point{std::chrono::seconds(10)};
    analytics::ClickEvent b=a; b.status_code=404;
    BOOST_TEST(repo.InsertBatch({a,b},nullptr));
    analytics::AggregateQuery q; q.slug="abc"; q.from={}; q.to=std::chrono::system_clock::time_point{std::chrono::seconds(100)};
    analytics::AggregateStats s; BOOST_TEST(repo.GetAggregateStats(q,&s,nullptr));
    BOOST_TEST(s.total_attempts==2); BOOST_TEST(s.successful_redirects==1);
    analytics::AggregateQuery q2=q; q2.slug="missing"; analytics::AggregateStats s2; repo.GetAggregateStats(q2,&s2,nullptr); BOOST_TEST(s2.total_attempts==0);
}

/**
 * [Unit][Analytics] Aggregates count every 3xx status as a successful redirect.
 *
 * Scenario: Insert events immediately inside and outside the redirection class.
 * Boundaries: 300 and unnamed 399 count as success; 299 and 400 do not.
 * On failure: Check the repository's status-class aggregation predicate.
 */
BOOST_AUTO_TEST_CASE(aggregate_redirect_status_class_boundaries)
{
    storage::memory::InMemoryClickEventRepository repo;
    analytics::ClickEvent event;
    event.slug = "boundary";
    event.link_id = "id-boundary";
    event.domain = "sho.rt";
    event.occurred_at = analytics::Timestamp{std::chrono::seconds{10}};
    for (const std::uint16_t code : {299, 300, 399, 400}) {
        event.status_code = code;
        BOOST_REQUIRE(repo.InsertBatch({event}, nullptr));
    }

    analytics::AggregateQuery query;
    query.slug = event.slug;
    query.from = {};
    query.to = analytics::Timestamp{std::chrono::seconds{100}};
    analytics::AggregateStats stats;
    BOOST_REQUIRE(repo.GetAggregateStats(query, &stats, nullptr));
    BOOST_TEST(stats.total_attempts == 4u);
    BOOST_TEST(stats.successful_redirects == 2u);
}
