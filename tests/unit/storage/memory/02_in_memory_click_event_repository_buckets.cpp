#define BOOST_TEST_MODULE InMemoryClickEventRepositoryBuckets
#include <boost/test/unit_test.hpp>

#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"
using namespace url_shortener;
BOOST_AUTO_TEST_CASE(hour_day_buckets)
{
    storage::memory::InMemoryClickEventRepository repo;
    analytics::ClickEvent e;
    e.slug = "s";
    e.link_id = "l";
    e.domain = "d";
    e.status_code = 302;
    e.occurred_at =
        std::chrono::system_clock::time_point {std::chrono::seconds(3599)};
    analytics::ClickEvent e2 = e;
    e2.occurred_at =
        std::chrono::system_clock::time_point {std::chrono::seconds(3600)};
    repo.InsertBatch({e, e2}, nullptr);
    analytics::AggregateQuery q;
    q.slug = "s";
    q.from = {};
    q.to = std::chrono::system_clock::time_point {std::chrono::seconds(7200)};
    q.bucket = analytics::AggregateBucket::hour;
    analytics::AggregateStats s;
    repo.GetAggregateStats(q, &s, nullptr);
    BOOST_TEST(s.time_buckets.size() == 2);
}

// Test type: unit (per-bucket 3xx breakdown, close-review L3 single-pass fix).
// Scenario: a bucketed GetAggregateStats must return each bucket's 3xx subset
//   (TimeBucketCount::successful_redirects) alongside its total count, computed
//   in the same single pass, so export.analytics needs no per-bucket re-scan.
// Boundaries: a bucket with mixed 3xx/non-3xx, a bucket with only non-3xx; the
//   per-bucket subset sums to the top-level successful_redirects and is <=
//   count.
// On failure first check: in_memory_click_event_repository.cpp
// GetAggregateStats
//   (by_bucket_success accumulation).
BOOST_AUTO_TEST_CASE(per_bucket_successful_redirects_in_one_pass)
{
    using TP = std::chrono::system_clock::time_point;
    const auto at = [](long long s) { return TP {std::chrono::seconds(s)}; };

    storage::memory::InMemoryClickEventRepository repo;
    analytics::ClickEvent base;
    base.slug = "s";
    base.link_id = "l";
    base.domain = "d";

    // Hour bucket [0,3600): two 3xx (301, 302) + one non-3xx (404) -> 3 total,
    // 2 successful.
    analytics::ClickEvent a = base;
    a.status_code = 301;
    a.occurred_at = at(10);
    analytics::ClickEvent b = base;
    b.status_code = 302;
    b.occurred_at = at(20);
    analytics::ClickEvent c = base;
    c.status_code = 404;
    c.occurred_at = at(30);
    // Hour bucket [3600,7200): one non-3xx only (500) -> 1 total, 0 successful.
    analytics::ClickEvent d = base;
    d.status_code = 500;
    d.occurred_at = at(3601);
    repo.InsertBatch({a, b, c, d}, nullptr);

    analytics::AggregateQuery q;
    q.slug = "s";
    q.from = {};
    q.to = at(7200);
    q.bucket = analytics::AggregateBucket::hour;
    analytics::AggregateStats s;
    BOOST_TEST(repo.GetAggregateStats(q, &s, nullptr));
    BOOST_TEST(s.time_buckets.size() == 2u);

    // Buckets are sorted ascending by bucket_start.
    const analytics::TimeBucketCount& first = s.time_buckets[0];
    const analytics::TimeBucketCount& second = s.time_buckets[1];
    BOOST_TEST(first.count == 3u);
    BOOST_TEST(first.successful_redirects == 2u);
    BOOST_TEST(second.count == 1u);
    BOOST_TEST(second.successful_redirects == 0u);

    // Per-bucket subset must sum to the top-level successful_redirects and
    // never exceed each bucket's count.
    BOOST_TEST(s.successful_redirects == 2u);
    BOOST_TEST(first.successful_redirects <= first.count);
    BOOST_TEST(second.successful_redirects <= second.count);
}
