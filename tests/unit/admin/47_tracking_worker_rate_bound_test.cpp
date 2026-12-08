// admin__47 - TrackingIngestWorker write-rate bound + thread containment
// (Task 06.0 subtask 06; D5 / T-207 regression for the admin__27 abort).
//
// Type: unit (worker over the in-memory identity repositories; a fake public
// link store; one deliberately-throwing tracking-event repository). These are
// the deterministic regressions for the two halves of the admin__27 abort root
// cause, without reproducing its timing-sensitive flood:
//
//  1. write-rate bound (the actual starvation cause): a full (sustained-load)
//     batch must yield the single-writer lock for at least
//     k_min_contended_yield between batches, NO MATTER how small the configured
//     flush_interval is, so a backlog cannot be drained back-to-back and starve
//     the shared admin_auth.db (admin login would then wait out its 5s
//     busy_timeout and throw). This is pinned deterministically as a pure
//     function of the yield-interval policy
//     (`contended_batch_yields_at_least_the_minimum`); the earlier wall-clock
//     "saturated queue" case was removed as flaky — it sampled real time with a
//     tolerance and proved nothing the deterministic case does not already pin.
//  2. thread containment (why the thrown error became a crash): an unexpected
//     exception from a storage write must be contained at the item boundary and
//     counted as a dropped backend failure - it must never escape the worker
//     thread and terminate the process.
//
// Boundaries: tiny vs. large configured interval; sustained-load (full batch)
// vs. light-load (partial batch); a storage write that throws. On failure first
// check: TrackingIngestWorker::next_wait_interval / process_one_guarded in
// src/tracking/tracking_ingest_worker.cpp.

#define BOOST_TEST_MODULE TrackingWorkerRateBound
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <url_shortener/analytics/identity_hasher.hpp>
#include <url_shortener/core/clock.hpp>
#include <url_shortener/fingerprint/fingerprint_normalizer.hpp>
#include <url_shortener/fingerprint/risk_score.hpp>
#include <url_shortener/fingerprint/suspicion_analyzer.hpp>
#include <url_shortener/storage/i_tracking_event_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_tracking_event_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_ingest_worker.hpp>

#include "support/tracking_worker_harness.hpp"

using namespace url_shortener;
using url_shortener::tracking_test::FakeLinkStore;
using url_shortener::tracking_test::makeItem;
using url_shortener::tracking_test::makePayload;

namespace
{

/// @brief A tracking-event repository whose Insert always throws, simulating an
/// unexpected (non-bool-mapped) backend error on the worker thread.
class ThrowingTrackingEventRepository final
    : public storage::ITrackingEventRepository
{
public:
    bool Insert(const storage::TrackingEventRecord&, std::string*) override
    {
        throw std::runtime_error("simulated unexpected backend failure");
    }

    bool HasAny(bool* out, std::string*) override
    {
        if (out != nullptr) {
            *out = false;
        }
        return true;
    }

    bool PerSlugCounts(const storage::AnalyticsRange&,
                       const std::vector<std::string>&,
                       std::map<std::string, storage::SlugIdentityCounts>* out,
                       std::string*) override
    {
        if (out != nullptr) {
            out->clear();
        }
        return true;
    }
    bool HasVisitorFingerprintEvent(const std::string&,
                                    const std::string&,
                                    bool* out,
                                    std::string*) override
    {
        if (out != nullptr) {
            *out = false;
        }
        return true;
    }
    bool HasVisitorIpEvent(const std::string&,
                           const std::string&,
                           bool* out,
                           std::string*) override
    {
        if (out != nullptr) {
            *out = false;
        }
        return true;
    }
};

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_worker_rate_bound)

// The inter-batch yield rule (D5 / T-207), pinned deterministically without a
// timing-sensitive flood. This is the exact bound that protects admin login:
// a full batch (sustained load - the starvation condition) must yield at least
// k_min_contended_yield (a window comfortably wider than SQLite's ~100 ms
// longest busy-handler sleep) NO MATTER how small the operator-configured
// flush_interval is (validated only as > 0, so as low as 1 ms); a partial batch
// (light load) uses the configured interval verbatim so ingestion is never
// slowed. The `true` argument is run()'s non-racy sustained-load signal
// (drained == batch_size). Boundaries: tiny vs. large configured interval;
// sustained-load (full batch) vs. light-load (partial batch).
// On failure first check: TrackingIngestWorker::next_wait_interval and
// k_min_contended_yield in tracking_ingest_worker.{hpp,cpp}.
BOOST_AUTO_TEST_CASE(contended_batch_yields_at_least_the_minimum)
{
    using namespace std::chrono;
    using worker_t = tracking::TrackingIngestWorker;
    const long long min_ms = worker_t::k_min_contended_yield.count();

    // Full batch (sustained load) + tiny configured interval -> clamped up to
    // the minimum, so a 5 ms (or 1 ms) flush interval can never starve admin
    // login.
    BOOST_TEST(worker_t::next_wait_interval(milliseconds(5), true).count()
               == min_ms);
    BOOST_TEST(worker_t::next_wait_interval(milliseconds(1), true).count()
               == min_ms);
    BOOST_TEST(worker_t::next_wait_interval(milliseconds(50), true).count()
               == min_ms);

    // A configured interval larger than the minimum wins while still contended.
    BOOST_TEST(worker_t::next_wait_interval(milliseconds(500), true).count()
               == 500);

    // Partial batch (light load) -> the configured interval verbatim (e.g. the
    // Playwright 50 ms backend keeps its 50 ms cadence).
    BOOST_TEST(worker_t::next_wait_interval(milliseconds(5), false).count()
               == 5);
    BOOST_TEST(worker_t::next_wait_interval(milliseconds(50), false).count()
               == 50);
    BOOST_TEST(worker_t::next_wait_interval(milliseconds(500), false).count()
               == 500);

    // The minimum must be comfortably larger than SQLite's ~100 ms longest busy
    // handler sleep, or a waiting admin writer could still miss every window.
    BOOST_TEST(min_ms > 100);
}

// An unexpected exception from a storage write is contained at the item
// boundary: flush_once returns normally, the item is counted as a backend-fail
// drop, and nothing escapes the worker thread (which would std::terminate).
BOOST_AUTO_TEST_CASE(unexpected_write_exception_is_contained)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    ThrowingTrackingEventRepository events;  // Insert() throws
    analytics::IdentityHasher hasher {"unit-test-identity-salt"};
    fingerprint::FingerprintNormalizer normalizer;
    fingerprint::SuspicionAnalyzer analyzer {fingerprint::RiskThresholds {}};
    FakeLinkStore links;
    links.addLive("live", "link-1");
    ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
    tracking::BoundedTrackingQueue queue {8};

    queue.try_enqueue(makeItem("live",
                               "thumbmark",
                               makePayload("fp-vis-1", "fp-print-1"),
                               "203.0.113.5"));

    tracking::TrackingIngestWorker worker {queue,
                                           visitors,
                                           fingerprints,
                                           ips,
                                           events,
                                           hasher,
                                           normalizer,
                                           analyzer,
                                           links,
                                           clock,
                                           /*batch_size=*/4,
                                           std::chrono::milliseconds(5)};

    // flush_once runs on this thread; a throw from Insert must not propagate.
    BOOST_CHECK_NO_THROW(worker.flush_once());
    BOOST_TEST(worker.metrics().dropped_backend_fail.load() == 1u);
}

BOOST_AUTO_TEST_SUITE_END()
