#define BOOST_TEST_MODULE admin_tracking_distinct_counts
#include <chrono>
#include <set>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "support/tracking_worker_harness.hpp"
#include "url_shortener/analytics/identity_hasher.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/risk_score.hpp"
#include "url_shortener/fingerprint/suspicion_analyzer.hpp"
#include "url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_tracking_event_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp"
#include "url_shortener/tracking/bounded_tracking_queue.hpp"
#include "url_shortener/tracking/tracking_ingest_worker.hpp"

// Test type: unit (the TrackingIngestWorker's per-visitor distinct counters and
//   signal dedup over the in-memory identity repositories — Task 06.0 defects 2
//   and 3, plus the write side of defect 1).
// Scenario: two visitors seen from the SAME network each count that network
//   (`known_ip_count == 1`, not only the first visitor ever seen from it); a
//   visitor seen with N distinct fingerprints counts N
//   (`known_fingerprint_count
//   == N`); a fingerprint seen twice keeps ONE row per signal name (latest
//   wins), never 2xN; a bot-signalled fingerprint persists `bad_bot_detected`
//   so `fingerprint.get` can return it.
// Boundaries: first vs repeat sighting of a (visitor, network) / (visitor,
//   fingerprint) pair; a signal re-posted by a second event.
// On failure first check: the delta block + reason persistence in
//   TrackingIngestWorker::process_one and AppendSignal upsert in the
//   fingerprint repositories.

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
    analytics::IdentityHasher hasher {"distinct-counts-salt"};
    fingerprint::FingerprintNormalizer normalizer;
    fingerprint::SuspicionAnalyzer analyzer {fingerprint::RiskThresholds {}};
    FakeLinkStore links;
    ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
    tracking::BoundedTrackingQueue queue {64};

    Rig()
    {
        links.addLive("s", "link-s");
        links.addLive("r", "link-r");
    }

    void drain()
    {
        // A short-lived worker drains the whole backlog (batch_size 64) in
        // accept order via one synchronous flush; its destructor does a final
        // drain of anything left (none here).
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
                                               64,
                                               std::chrono::milliseconds(5)};
        worker.flush_once();
    }
};

}  // namespace

// Scenario: two visitors from one network each count it (defect 2:
// known_ip_count
//   is "networks THIS visitor was seen from", not "networks new to the table").
BOOST_AUTO_TEST_CASE(each_visitor_counts_its_network)
{
    Rig rig;
    const std::string ip = "203.0.113.5";  // one /24 network
    rig.queue.try_enqueue(
        makeItem("s", "thumbmark", makePayload("vis-a", "fp-a"), ip));
    rig.queue.try_enqueue(
        makeItem("s", "thumbmark", makePayload("vis-b", "fp-b"), ip));
    rig.drain();

    std::string err;
    storage::VisitorListPage page;
    BOOST_REQUIRE(rig.visitors.List(storage::VisitorListQuery {}, &page, &err));
    BOOST_TEST(page.total == 2u);
    for (const auto& v : page.items) {
        BOOST_TEST(v.known_ip_count == 1u);
        BOOST_TEST(v.known_fingerprint_count == 1u);
    }
}

// Scenario: a visitor seen with 3 distinct fingerprints from one network counts
//   3 fingerprints and 1 network (defect 2).
BOOST_AUTO_TEST_CASE(visitor_counts_distinct_fingerprints_once_each)
{
    Rig rig;
    const std::string ip = "198.51.100.7";
    for (const char* fp : {"fp-1", "fp-2", "fp-3"}) {
        rig.queue.try_enqueue(
            makeItem("r", "thumbmark", makePayload("vis-m", fp), ip));
    }
    rig.drain();

    std::string err;
    storage::VisitorListPage page;
    BOOST_REQUIRE(rig.visitors.List(storage::VisitorListQuery {}, &page, &err));
    BOOST_REQUIRE(page.total == 1u);
    BOOST_TEST(page.items[0].known_fingerprint_count == 3u);
    BOOST_TEST(page.items[0].known_ip_count == 1u);
    // fp-2 and fp-3 are regenerations of a known visitor (>=1 prior
    // fingerprint).
    BOOST_TEST(page.items[0].regeneration_attempt_count == 2u);
}

// Scenario: a fingerprint seen twice lists each signal once (defect 3: the
// writer
//   previously appended the full set per event).
BOOST_AUTO_TEST_CASE(repeat_sighting_does_not_duplicate_signals)
{
    Rig rig;
    const std::string ip = "203.0.113.9";
    const std::string payload =
        makePayload("vis-x", "fp-x", "\"browser_family\":\"Chrome\"");
    rig.queue.try_enqueue(makeItem("s", "thumbmark", payload, ip));
    rig.drain();

    std::string err;
    storage::FingerprintListPage page;
    BOOST_REQUIRE(
        rig.fingerprints.List(storage::FingerprintListQuery {}, &page, &err));
    BOOST_REQUIRE(page.total == 1u);
    const std::string fp_id = page.items[0].id;
    std::vector<storage::FingerprintSignal> after_one;
    BOOST_REQUIRE(rig.fingerprints.ListSignals(fp_id, &after_one, &err));
    const std::size_t count_after_one = after_one.size();
    BOOST_TEST(count_after_one > 0u);

    // A second identical event for the same fingerprint.
    rig.queue.try_enqueue(makeItem("s", "thumbmark", payload, ip));
    rig.drain();

    std::vector<storage::FingerprintSignal> after_two;
    BOOST_REQUIRE(rig.fingerprints.ListSignals(fp_id, &after_two, &err));
    // Still one row per signal name, same count (latest value wins, no dup).
    BOOST_TEST(after_two.size() == count_after_one);
    std::set<std::string> names;
    for (const auto& s : after_two) {
        names.insert(s.name);
    }
    BOOST_TEST(names.size() == after_two.size());
    // Stable order by name. The comparison is wrapped in extra parentheses so
    // Boost.Test treats it as an opaque bool: its auto-decomposition of
    // relational operators misevaluates `std::string` ordering (it compares by
    // length, not lexicographically).
    for (std::size_t i = 1; i < after_two.size(); ++i) {
        BOOST_TEST((after_two[i - 1].name <= after_two[i].name));
    }
    // The fingerprint was seen twice.
    storage::FingerprintRecord rec;
    bool found = false;
    BOOST_REQUIRE(rig.fingerprints.GetById(fp_id, &rec, &found, &err));
    BOOST_REQUIRE(found);
    BOOST_TEST(rec.redirect_count == 2u);
}

// Scenario: a bot-signalled fingerprint persists the analyzer's reason codes so
//   fingerprint.get can return them (defect 1 write side).
BOOST_AUTO_TEST_CASE(bot_signal_persists_reason_codes)
{
    Rig rig;
    rig.queue.try_enqueue(
        makeItem("s",
                 "thumbmark",
                 makePayload("vis-bot", "fp-bot", "\"bot\":true"),
                 "203.0.113.11"));
    rig.drain();

    std::string err;
    storage::FingerprintListPage page;
    BOOST_REQUIRE(
        rig.fingerprints.List(storage::FingerprintListQuery {}, &page, &err));
    BOOST_REQUIRE(page.total == 1u);
    storage::FingerprintRecord rec;
    bool found = false;
    BOOST_REQUIRE(
        rig.fingerprints.GetById(page.items[0].id, &rec, &found, &err));
    BOOST_REQUIRE(found);
    bool has_bot = false;
    for (const std::string& r : rec.risk_reasons) {
        if (r == "bad_bot_detected") {
            has_bot = true;
        }
    }
    BOOST_TEST(has_bot);
}
