// admin__40 - TrackingIngestWorker per-item write pipeline (Task 06.0 subtask
// 06).
//
// Type: unit (worker over the in-memory identity repositories; injected
// ManualClock; a fake public link store). Scenario: flush_once turns a queued
// TrackingIngestItem into the expected identity + tracking_event rows; a slug
// that does not resolve (missing / disabled / deleted) is dropped and creates
// no identity row; current_risk_* comes only from the analyzer; counters
// accumulate additively; the stored referrer is origin-only; the peer IP is
// coarsened before hashing and never stored raw. Boundaries: live vs.
// unresolved slug; first vs. repeat sighting; benign vs. bot payload. On
// failure first check: TrackingIngestWorker::process_one in
// src/tracking/tracking_ingest_worker.cpp.

#define BOOST_TEST_MODULE TrackingIngestWorker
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

/// @brief Bundles the in-memory repos + collaborators so each case wires a
/// worker with one line.
struct Fixture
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

    std::unique_ptr<tracking::TrackingIngestWorker> makeWorker()
    {
        return std::make_unique<tracking::TrackingIngestWorker>(
            queue,
            visitors,
            fingerprints,
            ips,
            events,
            hasher,
            normalizer,
            analyzer,
            links,
            clock,
            /*batch_size=*/16,
            std::chrono::milliseconds(5));
    }

    std::uint64_t visitorCount()
    {
        storage::VisitorListPage page;
        std::string err;
        visitors.List(storage::VisitorListQuery {}, &page, &err);
        return page.total;
    }

    std::uint64_t fingerprintCount()
    {
        storage::FingerprintListPage page;
        std::string err;
        fingerprints.List(storage::FingerprintListQuery {}, &page, &err);
        return page.total;
    }

    std::uint64_t ipCount()
    {
        storage::IpListPage page;
        std::string err;
        ips.List(storage::IpListQuery {}, &page, &err);
        return page.total;
    }
};

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_ingest_worker)

BOOST_AUTO_TEST_CASE(live_slug_produces_identity_and_event_rows)
{
    Fixture fx;
    fx.clock.set(std::chrono::system_clock::from_time_t(1700000000));
    fx.links.addLive("live", "link-1");

    fx.queue.try_enqueue(
        makeItem("live",
                 "thumbmark",
                 makePayload("fp-vis-1", "fp-print-1"),
                 "203.0.113.5",
                 "https://ref.example.com/secret/path?token=abc"));
    auto worker = fx.makeWorker();
    worker->flush_once();

    BOOST_TEST(fx.events.size() == 1u);
    BOOST_TEST(fx.visitorCount() == 1u);
    BOOST_TEST(fx.fingerprintCount() == 1u);
    BOOST_TEST(fx.ipCount() == 1u);

    const auto rows = fx.events.events();
    BOOST_REQUIRE(rows.size() == 1u);
    BOOST_TEST(rows[0].slug == "live");
    BOOST_TEST(rows[0].link_id == "link-1");
    BOOST_TEST(rows[0].occurred_at == 1700000000);
    // Referrer is reduced to origin-only (no path/query/secret).
    BOOST_TEST(rows[0].referrer_bounded == "https://ref.example.com");
    // Surrogate links present; never a hash.
    BOOST_TEST(!rows[0].visitor_profile_id.empty());
    BOOST_TEST(!rows[0].fingerprint_id.empty());
    BOOST_TEST(!rows[0].ip_id.empty());

    // IP stored coarsened (/24), never the raw host octet.
    storage::IpListPage ip_page;
    std::string err;
    fx.ips.List(storage::IpListQuery {}, &ip_page, &err);
    BOOST_REQUIRE(ip_page.items.size() == 1u);
    BOOST_TEST(ip_page.items[0].ip_coarse == "203.0.113.0/24");

    // Benign payload -> low risk, set from the analyzer only.
    BOOST_TEST(rows[0].risk_level == "low");
}

BOOST_AUTO_TEST_CASE(unresolved_slug_is_dropped_no_identity_rows)
{
    Fixture fx;
    fx.links.addLive("live", "link-1");
    fx.links.addDisabled("disabled", "link-2");
    fx.links.addDeleted("deleted", "link-3");

    fx.queue.try_enqueue(makeItem("missing",
                                  "thumbmark",
                                  makePayload("fp-vis-x", "fp-print-x"),
                                  "203.0.113.9"));
    fx.queue.try_enqueue(makeItem("disabled",
                                  "thumbmark",
                                  makePayload("fp-vis-y", "fp-print-y"),
                                  "203.0.113.9"));
    fx.queue.try_enqueue(makeItem("deleted",
                                  "thumbmark",
                                  makePayload("fp-vis-z", "fp-print-z"),
                                  "203.0.113.9"));
    auto worker = fx.makeWorker();
    worker->flush_once();

    BOOST_TEST(fx.events.size() == 0u);
    BOOST_TEST(fx.visitorCount() == 0u);
    BOOST_TEST(fx.fingerprintCount() == 0u);
    BOOST_TEST(fx.ipCount() == 0u);
    BOOST_TEST(worker->metrics().dropped_unresolved_slug.load() == 3u);
    BOOST_TEST(worker->metrics().written.load() == 0u);
}

BOOST_AUTO_TEST_CASE(repeat_sighting_accumulates_counters_on_one_row)
{
    Fixture fx;
    fx.clock.set(std::chrono::system_clock::from_time_t(1700000000));
    fx.links.addLive("live", "link-1");

    for (int i = 0; i < 3; ++i) {
        fx.queue.try_enqueue(makeItem("live",
                                      "thumbmark",
                                      makePayload("fp-vis-1", "fp-print-1"),
                                      "203.0.113.5"));
    }
    auto worker = fx.makeWorker();
    worker->flush_once();

    // Same raw visitor/fingerprint/coarse-IP -> one row each.
    BOOST_TEST(fx.visitorCount() == 1u);
    BOOST_TEST(fx.fingerprintCount() == 1u);
    BOOST_TEST(fx.ipCount() == 1u);
    BOOST_TEST(fx.events.size() == 3u);

    storage::FingerprintListPage fp_page;
    std::string err;
    fx.fingerprints.List(storage::FingerprintListQuery {}, &fp_page, &err);
    BOOST_REQUIRE(fp_page.items.size() == 1u);
    storage::FingerprintRecord rec;
    bool found = false;
    fx.fingerprints.GetById(fp_page.items[0].id, &rec, &found, &err);
    BOOST_REQUIRE(found);
    BOOST_TEST(rec.redirect_count == 3u);  // additive, not clobbered
}

BOOST_AUTO_TEST_CASE(bot_payload_raises_risk_level_from_analyzer)
{
    Fixture fx;
    fx.clock.set(std::chrono::system_clock::from_time_t(1700000000));
    fx.links.addLive("live", "link-1");

    // bot + anti_detect_browser are scored by the analyzer; a client cannot set
    // the risk directly (no risk field exists) - the level is derived.
    const std::string payload = makePayload(
        "fp-vis-bot",
        "fp-print-bot",
        "\"bot\":true,\"anti_detect_browser\":true,\"anomaly_score\":0.95");
    fx.queue.try_enqueue(makeItem("live", "thumbmark", payload, "203.0.113.7"));
    auto worker = fx.makeWorker();
    worker->flush_once();

    const auto rows = fx.events.events();
    BOOST_REQUIRE(rows.size() == 1u);
    BOOST_TEST(rows[0].risk_level != "low");
    BOOST_TEST(rows[0].risk_score > 0u);
}

// Close-review H2: a forged POST that claims provider "fingerprint_pro" and
// asserts every strong client signal must NOT produce a critical profile. With
// no server verification this run (pro_verified == false), the worker treats
// the client-asserted Pro label as unverified identity and the analyzer caps
// the level below critical — closing the client-choosable-provider cap bypass.
BOOST_AUTO_TEST_CASE(
    client_asserted_pro_cannot_reach_critical_from_client_signals)
{
    Fixture fx;
    fx.clock.set(std::chrono::system_clock::from_time_t(1700000000));
    fx.links.addLive("live", "link-1");

    const std::string payload = makePayload(
        "fp-vis-forge",
        "fp-print-forge",
        "\"bot\":true,\"anti_detect_browser\":true,\"tampering\":true,"
        "\"tampering_confidence\":0.9,\"anomaly_score\":0.99,"
        "\"virtual_machine\":true");
    fx.queue.try_enqueue(
        makeItem("live", "fingerprint_pro", payload, "203.0.113.8"));
    auto worker = fx.makeWorker();
    worker->flush_once();

    const auto rows = fx.events.events();
    BOOST_REQUIRE(rows.size() == 1u);
    // Score saturates from the client signals, but the level is capped.
    BOOST_TEST(rows[0].risk_level != "critical");
    BOOST_TEST(rows[0].risk_score > 0u);
}

BOOST_AUTO_TEST_SUITE_END()
