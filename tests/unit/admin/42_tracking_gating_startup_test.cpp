// admin__42 - tracking startup gating / force-off (Task 06.0 subtask 06;
// threat model T-217 / T-177; ADR 0004 §10).
//
// Type: unit (two complementary checks, no server/socket).
//   1. Structural scan of the one owner of the gate (src/main.cpp): enabling
//      --fingerprint-tracking-enabled WITHOUT --admin-enabled forces tracking
//      off with a salt-free startup message; with admin + an unusable identity
//      salt the worker is never constructed (forced off, salt-free message).
//      The scan also proves no log call in main.cpp ever passes the salt value.
//   2. Live behaviour of the belt-and-suspenders gate in real code: an empty /
//      default salt makes IdentityHasher::usable() false, and a
//      TrackingIngestWorker refuses to construct (throws) over an unusable
//      hasher - so even if the startup gate were bypassed, no weakly-keyed
//      identity hash is ever produced.
// Scenario: the force-off branches and salt-free messages exist; the worker
// ctor
//   rejects an unusable hasher.
// Boundaries: admin-disabled branch vs. unusable-salt branch; usable vs.
// unusable
//   hasher; the salt config field never co-occurs with a logger call.
// On failure first check: the tracking force-off gate in src/main.cpp (around
// the
//   "tracking_forced_off" warn) and TrackingIngestWorker's ctor usable() guard.

#define BOOST_TEST_MODULE tracking_gating_startup
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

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
namespace fs = std::filesystem;

namespace
{

/// @brief Reads a whole file into a string; empty when it cannot be opened.
std::string read_file(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

/// @brief The project source root, or empty when SOURCE_DIR is undefined.
fs::path source_root()
{
#ifdef SOURCE_DIR
    return fs::path(SOURCE_DIR);
#else
    return {};
#endif
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_gating_startup)

// Scenario: src/main.cpp carries both force-off branches and the salt-free
//   messages, and never logs the salt value.
// Boundaries: admin-disabled branch; unusable-salt branch; salt-vs-logger.
BOOST_AUTO_TEST_CASE(main_cpp_has_salt_free_force_off_gate)
{
    const fs::path root = source_root();
    if (root.empty()) {
        BOOST_TEST_MESSAGE("SOURCE_DIR not defined; skipping (run via CTest)");
        return;
    }
    const std::string src = read_file(root / "src" / "main.cpp");
    BOOST_REQUIRE_MESSAGE(!src.empty(), "src/main.cpp empty/unreadable");

    // Branch 1: tracking enabled without --admin-enabled forces off.
    BOOST_TEST(src.find("tracking_enabled && !config.admin.enabled")
               != std::string::npos);
    // Branch 2: admin + an unusable identity salt forces off (worker never
    // built).
    BOOST_TEST(src.find("!tracking_hasher->usable()") != std::string::npos);
    // Both branches emit the salt-free force-off marker.
    BOOST_TEST(src.find("tracking_forced_off") != std::string::npos);
    // The public server still starts in both cases (the message says so).
    BOOST_TEST(src.find("public server still starts") != std::string::npos);

    // No log call in main.cpp passes the salt value: the salt config field name
    // and a logger call never appear on the same line (the salt is used only to
    // construct IdentityHasher, never logged; T-177).
    std::istringstream lines(src);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.find("analytics_client_hash_salt") != std::string::npos) {
            BOOST_TEST(line.find("logger.") == std::string::npos,
                       "a logger call references the salt in: " << line);
        }
    }
}

// Scenario: the empty/default salt is refused by IdentityHasher (the gate's
//   trigger); a usable salt is accepted.
BOOST_AUTO_TEST_CASE(empty_salt_is_unusable)
{
    analytics::IdentityHasher empty("");
    BOOST_TEST(!empty.usable());

    analytics::IdentityHasher real("a-strong-non-default-identity-salt");
    BOOST_TEST(real.usable());
}

// Scenario: the worker refuses to construct over an unusable hasher (belt-and-
//   suspenders T-177), and constructs fine over a usable one.
// On failure first check: the usable() guard in TrackingIngestWorker's ctor.
BOOST_AUTO_TEST_CASE(worker_refuses_to_construct_on_unusable_salt)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    storage::InMemoryTrackingEventRepository events;
    fingerprint::FingerprintNormalizer normalizer;
    fingerprint::SuspicionAnalyzer analyzer {fingerprint::RiskThresholds {}};
    tracking_test::FakeLinkStore links;
    ManualClock clock {std::chrono::system_clock::from_time_t(0)};
    tracking::BoundedTrackingQueue queue {16};

    analytics::IdentityHasher unusable("");  // empty salt -> usable() == false
    BOOST_CHECK_THROW(
        tracking::TrackingIngestWorker(queue,
                                       visitors,
                                       fingerprints,
                                       ips,
                                       events,
                                       unusable,
                                       normalizer,
                                       analyzer,
                                       links,
                                       clock,
                                       16,
                                       std::chrono::milliseconds(5)),
        std::invalid_argument);

    // A usable salt constructs without throwing (sanity: the guard is specific
    // to the unusable salt, not a blanket refusal).
    analytics::IdentityHasher usable("a-strong-non-default-identity-salt");
    BOOST_CHECK_NO_THROW(
        tracking::TrackingIngestWorker(queue,
                                       visitors,
                                       fingerprints,
                                       ips,
                                       events,
                                       usable,
                                       normalizer,
                                       analyzer,
                                       links,
                                       clock,
                                       16,
                                       std::chrono::milliseconds(5)));
}

BOOST_AUTO_TEST_SUITE_END()
