// admin__44 - ingest-time string hardening (Task 06.0 subtask 06; threat model
// G4 / T-212 / T-205 / T-211).
//
// Type: unit (worker over the in-memory identity repositories; a FakeLinkStore;
// injected ManualClock). Scenario: at write the worker stores a hostile
// `referrer` origin-only, a `provider` only from the allowlisted set (never a
// free client string), and every persisted signal value StripControl-ed and
// length-capped to 128 bytes; no table carries a user-agent column, so a
// hostile UA carried transiently never reaches any stored string. Boundaries:
// markup / control bytes / over-long value in the referrer and a signal; a free
// provider claim vs. an allowlisted one. On failure first check: the referrer
// reduction, provider stamping (fp::to_string(env.provider)), and the
// AppendSignal loop in TrackingIngestWorker::process_one, plus
// FingerprintNormalizer's strip_and_cap.

#define BOOST_TEST_MODULE tracking_string_hardening
#include <algorithm>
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

/// @brief Bundles the repos + collaborators; writes one item then exposes
/// reads.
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
    ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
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

    /// @brief The single stored fingerprint record (requires exactly one).
    storage::FingerprintRecord onlyFingerprint()
    {
        storage::FingerprintListPage page;
        std::string err;
        fingerprints.List(storage::FingerprintListQuery {}, &page, &err);
        BOOST_REQUIRE(page.items.size() == 1u);
        storage::FingerprintRecord rec;
        bool found = false;
        fingerprints.GetById(page.items[0].id, &rec, &found, &err);
        BOOST_REQUIRE(found);
        return rec;
    }
};

/// @brief Whether @p s contains any ASCII control byte (< 0x20 or 0x7f).
bool has_control(const std::string& s)
{
    return std::any_of(s.begin(),
                       s.end(),
                       [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_string_hardening)

// Scenario: a hostile referrer (markup + path + query) is stored origin-only.
// Boundaries: markup/path/query stripped; only scheme+host remain.
BOOST_AUTO_TEST_CASE(referrer_is_stored_origin_only)
{
    Rig rig;
    rig.queue.try_enqueue(makeItem(
        "live",
        "thumbmark",
        makePayload("fp-vis-1", "fp-print-1"),
        "203.0.113.5",
        "https://evil.example.com/<script>alert(1)</script>?token=secret"));
    rig.flush();

    const auto rows = rig.events.events();
    BOOST_REQUIRE(rows.size() == 1u);
    BOOST_TEST(rows[0].referrer_bounded == "https://evil.example.com");
    BOOST_TEST(rows[0].referrer_bounded.find("<script>") == std::string::npos);
    BOOST_TEST(rows[0].referrer_bounded.find('?') == std::string::npos);
    BOOST_TEST(rows[0].referrer_bounded.size() <= 256u);
}

// Scenario: the stored provider is always one of the allowlisted labels; a free
//   client provider string never lands in fingerprint.provider.
BOOST_AUTO_TEST_CASE(provider_is_allowlisted_never_a_free_string)
{
    {
        Rig rig;
        rig.queue.try_enqueue(makeItem("live",
                                       "thumbmark",
                                       makePayload("fp-vis-a", "fp-print-a"),
                                       "203.0.113.5"));
        rig.flush();
        BOOST_TEST(rig.onlyFingerprint().provider == "thumbmark");
    }
    {
        // A free, non-allowlisted provider claim folds to the safe default
        // (noop), never stored as the attacker string.
        Rig rig;
        rig.queue.try_enqueue(makeItem("live",
                                       "<img src=x onerror=alert(1)>",
                                       makePayload("fp-vis-b", "fp-print-b"),
                                       "203.0.113.5"));
        rig.flush();
        const std::string provider = rig.onlyFingerprint().provider;
        BOOST_TEST((provider == "noop" || provider == "thumbmark"
                    || provider == "fingerprint_pro"));
        BOOST_TEST(provider == "noop");
        BOOST_TEST(provider.find("<img") == std::string::npos);
    }
}

// Scenario: a persisted signal value with markup + control bytes + over-length
// is
//   StripControl-ed and capped to 128 bytes.
// Boundaries: control bytes removed; length <= 128.
BOOST_AUTO_TEST_CASE(signal_value_is_stripped_and_capped)
{
    Rig rig;
    // browser_family is a persisted signal. Pack markup, JSON-escaped control
    // bytes (\u0001\u0002), and >128 printable chars; expect StripControl +
    // cap.
    std::string value = "<img src=x onerror=alert(1)>\\u0001\\u0002";
    value.append(200, 'A');
    rig.queue.try_enqueue(makeItem(
        "live",
        "thumbmark",
        makePayload(
            "fp-vis-s", "fp-print-s", "\"browser_family\":\"" + value + "\""),
        "203.0.113.5"));
    rig.flush();

    std::vector<storage::FingerprintSignal> signals;
    std::string err;
    const auto fp = rig.onlyFingerprint();
    BOOST_REQUIRE(rig.fingerprints.ListSignals(fp.id, &signals, &err));

    const storage::FingerprintSignal* bf = nullptr;
    for (const auto& s : signals) {
        if (s.name == "browser_family") {
            bf = &s;
            break;
        }
    }
    BOOST_REQUIRE(bf != nullptr);
    BOOST_TEST(bf->value.size() <= 128u);
    BOOST_TEST(!has_control(bf->value));
}

// Scenario: no table carries a user-agent column, so a hostile transient UA
// never
//   reaches any stored string (T-211). A sentinel UA is swept across every
//   stored field of every identity/tracking row.
BOOST_AUTO_TEST_CASE(user_agent_is_never_stored)
{
    Rig rig;
    const std::string ua_sentinel = "UA-SENTINEL-must-not-be-stored-9f3c";
    auto item = makeItem("live",
                         "thumbmark",
                         makePayload("fp-vis-ua", "fp-print-ua"),
                         "203.0.113.5");
    item.user_agent = ua_sentinel;
    rig.queue.try_enqueue(item);
    rig.flush();

    // tracking_event rows.
    for (const auto& e : rig.events.events()) {
        BOOST_TEST(e.slug.find(ua_sentinel) == std::string::npos);
        BOOST_TEST(e.referrer_bounded.find(ua_sentinel) == std::string::npos);
    }
    // fingerprint record + its signals.
    const auto fp = rig.onlyFingerprint();
    BOOST_TEST(fp.provider.find(ua_sentinel) == std::string::npos);
    std::vector<storage::FingerprintSignal> signals;
    std::string err;
    BOOST_REQUIRE(rig.fingerprints.ListSignals(fp.id, &signals, &err));
    for (const auto& s : signals) {
        BOOST_TEST(s.value.find(ua_sentinel) == std::string::npos);
    }
    // ip record coarse value.
    storage::IpListPage ip_page;
    rig.ips.List(storage::IpListQuery {}, &ip_page, &err);
    for (const auto& ip : ip_page.items) {
        BOOST_TEST(ip.ip_coarse.find(ua_sentinel) == std::string::npos);
    }
}

BOOST_AUTO_TEST_SUITE_END()
