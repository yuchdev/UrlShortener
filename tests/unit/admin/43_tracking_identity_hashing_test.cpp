// admin__43 - Server-side identity hashing; client `*_hash` is ignored
// (Task 06.0 subtask 06; threat model G1 / T-206).
//
// Type: unit. Scenario: the worker computes every join key as
// HMAC(subkey, raw value) over the server salt; a client-supplied field whose
// name ends in `_hash` never becomes a key. Boundaries: (a) two posts with the
// SAME raw fingerprint but DIFFERENT client `fingerprint_hash` collide onto ONE
// row (server HMAC is the key); (b) two posts with DIFFERENT raw fingerprints
// but the SAME client `fingerprint_hash` stay TWO rows (a client cannot force a
// collision). On failure first check: the hashing + reconcile steps in
// TrackingIngestWorker::process_one and FingerprintNormalizer's `_hash`
// dropping.

#define BOOST_TEST_MODULE TrackingIdentityHashing
#include <chrono>
#include <memory>
#include <string>

#include <boost/test/unit_test.hpp>
#include <url_shortener/analytics/identity_hasher.hpp>
#include <url_shortener/core/clock.hpp>
#include <url_shortener/fingerprint/fingerprint_normalizer.hpp>
#include <url_shortener/fingerprint/risk_score.hpp>
#include <url_shortener/fingerprint/suspicion_analyzer.hpp>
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

struct Rig
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    storage::InMemoryTrackingEventRepository events;
    analytics::IdentityHasher hasher {"unit-test-identity-salt"};
    fingerprint::FingerprintNormalizer normalizer;
    fingerprint::SuspicionAnalyzer analyzer {fingerprint::RiskThresholds {}};
    FakeLinkStore links;
    ManualClock clock {std::chrono::system_clock::from_time_t(0)};
    tracking::BoundedTrackingQueue queue {64};

    Rig() { links.addLive("live", "link-1"); }

    void flush()
    {
        tracking::TrackingIngestWorker worker(queue,
                                              visitors,
                                              fingerprints,
                                              ips,
                                              events,
                                              hasher,
                                              normalizer,
                                              analyzer,
                                              links,
                                              clock,
                                              16,
                                              std::chrono::milliseconds(5));
        worker.flush_once();
    }

    std::uint64_t fingerprintCount()
    {
        storage::FingerprintListPage page;
        std::string err;
        fingerprints.List(storage::FingerprintListQuery {}, &page, &err);
        return page.total;
    }
};

// A bogus client-supplied join key the worker must ignore (never stored /
// keyed).
const char* k_client_hash =
    "\"fingerprint_hash\":"
    "\"ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff\"";

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_identity_hashing)

BOOST_AUTO_TEST_CASE(same_raw_value_collides_despite_different_client_hash)
{
    Rig rig;
    // Same raw fingerprint value "fp-print-A"; different client
    // fingerprint_hash claims. The server HMAC of the raw value is identical,
    // so both map to ONE row (the client field is ignored).
    rig.queue.try_enqueue(
        makeItem("live",
                 "thumbmark",
                 makePayload("fp-vis-A", "fp-print-A", k_client_hash),
                 "203.0.113.5"));
    rig.queue.try_enqueue(
        makeItem("live",
                 "thumbmark",
                 makePayload("fp-vis-A",
                             "fp-print-A",
                             "\"fingerprint_hash\":"
                             "\"00000000000000000000000000000000000000000000000"
                             "000000000000000\""),
                 "203.0.113.5"));
    rig.flush();

    BOOST_TEST(rig.fingerprintCount() == 1u);
    BOOST_TEST(rig.events.size() == 2u);
}

BOOST_AUTO_TEST_CASE(different_raw_values_do_not_collide_via_client_hash)
{
    Rig rig;
    // Different raw fingerprint values, but the SAME client fingerprint_hash. A
    // client cannot force a collision: two distinct server HMACs -> two rows.
    rig.queue.try_enqueue(
        makeItem("live",
                 "thumbmark",
                 makePayload("fp-vis-A", "fp-print-A", k_client_hash),
                 "203.0.113.5"));
    rig.queue.try_enqueue(
        makeItem("live",
                 "thumbmark",
                 makePayload("fp-vis-B", "fp-print-B", k_client_hash),
                 "203.0.113.5"));
    rig.flush();

    BOOST_TEST(rig.fingerprintCount() == 2u);
}

BOOST_AUTO_TEST_SUITE_END()
