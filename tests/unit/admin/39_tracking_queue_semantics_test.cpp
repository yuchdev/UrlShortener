// admin__39 - BoundedTrackingQueue semantics (Task 06.0 subtask 06).
//
// Type: unit. Scenario: the bounded, drop-on-overflow ingest queue that
// decouples the public handler (producer) from the worker (consumer).
// Boundaries: capacity 0 rejected; drop-on-overflow at capacity; move-in/out;
// wait_dequeue timeout + notify_stop wake; concurrent enqueue/dequeue is
// race-free. On failure first check: BoundedTrackingQueue try_enqueue /
// try_dequeue / wait_dequeue / get_stats in
// src/tracking/bounded_tracking_queue.cpp.

#define BOOST_TEST_MODULE TrackingQueueSemantics
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_item.hpp>

using url_shortener::tracking::BoundedTrackingQueue;
using url_shortener::tracking::EnqueueResult;
using url_shortener::tracking::QueueStats;
using url_shortener::tracking::TrackingIngestItem;
using url_shortener::tracking::TrackingItemKind;

namespace
{

TrackingIngestItem makeItem(const std::string& slug)
{
    TrackingIngestItem item;
    item.kind = TrackingItemKind::fingerprint;
    item.slug = slug;
    item.raw_payload = "{}";
    return item;
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_queue_semantics)

BOOST_AUTO_TEST_CASE(zero_capacity_is_rejected)
{
    BOOST_CHECK_THROW(BoundedTrackingQueue(0), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(enqueue_dequeue_roundtrip_preserves_payload)
{
    BoundedTrackingQueue queue(4);
    BOOST_TEST(
        (queue.try_enqueue(makeItem("alpha")) == EnqueueResult::enqueued));
    TrackingIngestItem out;
    BOOST_TEST(queue.try_dequeue(out));
    BOOST_TEST(out.slug == "alpha");
    // Empty now.
    BOOST_TEST(!queue.try_dequeue(out));
}

BOOST_AUTO_TEST_CASE(drop_on_overflow_at_capacity)
{
    BoundedTrackingQueue queue(2);
    BOOST_TEST((queue.try_enqueue(makeItem("a")) == EnqueueResult::enqueued));
    BOOST_TEST((queue.try_enqueue(makeItem("b")) == EnqueueResult::enqueued));
    // Third over capacity is dropped (not blocking, not evicting).
    BOOST_TEST(
        (queue.try_enqueue(makeItem("c")) == EnqueueResult::dropped_full));
    const QueueStats stats = queue.get_stats();
    BOOST_TEST(stats.depth == 2u);
    BOOST_TEST(stats.enqueued_total == 2u);
    BOOST_TEST(stats.dropped_total == 1u);
}

BOOST_AUTO_TEST_CASE(wait_dequeue_times_out_on_empty_then_notify_stop_wakes)
{
    BoundedTrackingQueue queue(2);
    TrackingIngestItem out;
    const auto start = std::chrono::steady_clock::now();
    BOOST_TEST(!queue.wait_dequeue(out, std::chrono::milliseconds(20)));
    const long long elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start)
            .count();
    BOOST_TEST(elapsed_ms >= 15);

    // notify_stop must wake a blocked waiter with an empty queue.
    std::thread waiter(
        [&]
        {
            TrackingIngestItem w;
            BOOST_TEST(!queue.wait_dequeue(w, std::chrono::seconds(5)));
        });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    queue.notify_stop();
    waiter.join();
}

BOOST_AUTO_TEST_CASE(concurrent_enqueue_dequeue_is_race_free)
{
    BoundedTrackingQueue queue(1024);
    constexpr int k_items = 2000;
    std::atomic<int> consumed {0};
    std::thread consumer(
        [&]
        {
            TrackingIngestItem out;
            while (consumed.load() < k_items) {
                if (queue.wait_dequeue(out, std::chrono::milliseconds(50))) {
                    consumed.fetch_add(1);
                }
            }
        });
    int enqueued = 0;
    while (enqueued < k_items) {
        if (queue.try_enqueue(makeItem("x")) == EnqueueResult::enqueued) {
            ++enqueued;
        }
    }
    consumer.join();
    BOOST_TEST(consumed.load() == k_items);
}

BOOST_AUTO_TEST_SUITE_END()
