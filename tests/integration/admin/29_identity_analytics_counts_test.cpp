// admin__29 - the admin analytics reads count the populated identity graph
// (Task 06.0 defects 4/5/6; integration).
//
// Type: integration (the TrackingIngestWorker writes a determined dataset into
// a real SQLite identity store; SqlAdminAnalyticsRepository then reads the
// overview identity/risk totals, the suspicious series, the per-link visitor
// list, and the per-slug counts over the SAME file). Scenario: a small, fully
// determined dataset (a shifter with regenerations, a bot with bot+tampering
// signals, two calm visitors, all from one /24) produces exact
// distinct-identity counts, risk counts, a non-empty suspicious series, a
// per-link visitor total, and per-slug figures that FOLLOW the requested range
// (a past window reads zero). On failure first check: the
// SqlTrackingEventRepository analytics methods and the
// SqlAdminAnalyticsRepository delegation.

#define BOOST_TEST_MODULE identity_analytics_counts
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <random>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "../../unit/admin/support/tracking_worker_harness.hpp"
#include "url_shortener/analytics/identity_hasher.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/risk_score.hpp"
#include "url_shortener/fingerprint/suspicion_analyzer.hpp"
#include "url_shortener/storage/sql/sql_admin_analytics_repository.hpp"
#include "url_shortener/storage/sql/sql_fingerprint_repository.hpp"
#include "url_shortener/storage/sql/sql_identity_schema.hpp"
#include "url_shortener/storage/sql/sql_ip_address_repository.hpp"
#include "url_shortener/storage/sql/sql_tracking_event_repository.hpp"
#include "url_shortener/storage/sql/sql_visitor_profile_repository.hpp"
#include "url_shortener/tracking/bounded_tracking_queue.hpp"
#include "url_shortener/tracking/tracking_ingest_worker.hpp"

using namespace url_shortener;
namespace sql = url_shortener::storage::sql;
namespace fs = std::filesystem;
using url_shortener::tracking_test::FakeLinkStore;
using url_shortener::tracking_test::makeItem;
using url_shortener::tracking_test::makePayload;

namespace
{

constexpr long long k_now = 1700000000;
const std::string k_ip = "203.0.113.5";  // one /24 network

std::string freshSqlitePath()
{
    std::random_device device;
    const auto draw = (static_cast<unsigned long long>(device()) << 32U)
        ^ static_cast<unsigned long long>(device());
    char buffer[64];
    std::snprintf(
        buffer, sizeof(buffer), "us_identity_counts_%llx.sqlite3", draw);
    const std::string path = (fs::temp_directory_path() / buffer).string();
    soci::session s(soci::sqlite3, path);
    sql::SqlIdentitySchema::Bootstrap(s, false);
    return path;
}

}  // namespace

BOOST_AUTO_TEST_SUITE(identity_analytics_counts)

BOOST_AUTO_TEST_CASE(overview_and_link_reads_count_the_populated_graph)
{
    const std::string path = freshSqlitePath();

    // Writer-dedicated repos (own connections), exactly as main.cpp wires them.
    sql::SqlVisitorProfileRepository w_visitors {path, 250};
    sql::SqlFingerprintRepository w_fingerprints {path, 250};
    sql::SqlIpAddressRepository w_ips {path, 250};
    sql::SqlTrackingEventRepository w_events {path, 250};
    analytics::IdentityHasher hasher {"counts-29-salt"};
    fingerprint::FingerprintNormalizer normalizer;
    fingerprint::SuspicionAnalyzer analyzer {fingerprint::RiskThresholds {}};
    FakeLinkStore links;
    links.addLive("r", "link-r");
    links.addLive("c", "link-c");
    ManualClock clock {std::chrono::system_clock::from_time_t(k_now)};
    tracking::BoundedTrackingQueue queue {64};

    // Shifter: 5 fingerprints (fp-s1.. are regenerations); the 5th finds 3
    // stored regenerations and scores regeneration_burst -> medium
    // (suspicious).
    for (int i = 0; i < 5; ++i) {
        queue.try_enqueue(
            makeItem("r",
                     "thumbmark",
                     makePayload("vis-s", "fp-s" + std::to_string(i)),
                     k_ip));
    }
    // Bot: bot + tampering(0.95) -> high (suspicious), bot/tampering signals
    // set.
    queue.try_enqueue(makeItem(
        "r",
        "thumbmark",
        makePayload(
            "vis-bot",
            "fp-bot",
            "\"bot\":true,\"tampering\":true,\"tampering_confidence\":0.95"),
        k_ip));
    // Two calm visitors on a different slug (low risk).
    queue.try_enqueue(
        makeItem("c", "thumbmark", makePayload("vis-c1", "fp-c1"), k_ip));
    queue.try_enqueue(
        makeItem("c", "thumbmark", makePayload("vis-c2", "fp-c2"), k_ip));

    {
        tracking::TrackingIngestWorker worker {queue,
                                               w_visitors,
                                               w_fingerprints,
                                               w_ips,
                                               w_events,
                                               hasher,
                                               normalizer,
                                               analyzer,
                                               links,
                                               clock,
                                               64,
                                               std::chrono::milliseconds(5)};
        worker.flush_once();
        BOOST_TEST(worker.metrics().written.load() == 8u);
    }

    sql::SqlAdminAnalyticsRepository analytics_repo {path};
    std::string err;

    storage::AnalyticsRange all;
    all.from_epoch_seconds = 0;
    all.to_epoch_seconds = k_now + 3600;

    // Defect 4: distinct identity counts.
    storage::IdentityCounts ids;
    BOOST_REQUIRE(analytics_repo.distinctIdentityCounts(all, &ids, &err));
    BOOST_TEST(ids.unique_visitor_profiles == 4u);  // s, bot, c1, c2
    BOOST_TEST(ids.unique_fingerprints == 8u);  // 5 + 1 + 2
    BOOST_TEST(ids.unique_ips == 1u);

    // Defect 4: risk counts with the implemented definitions.
    storage::RiskCounts risk;
    BOOST_REQUIRE(analytics_repo.riskCounts(all, &risk, &err));
    BOOST_TEST(risk.suspicious_events
               == 2u);  // shifter's 5th (medium) + bot (high)
    BOOST_TEST(risk.bot_events == 1u);  // fp-bot has bot='1'
    BOOST_TEST(risk.tampering_events == 1u);  // fp-bot has tampering='1'
    BOOST_TEST(risk.fingerprint_regeneration_attempts == 4u);  // fp-s1..fp-s4

    // Defect 4: suspicious series (non-empty, sums to suspicious_events).
    std::vector<storage::AnalyticsSeriesPoint> series;
    BOOST_REQUIRE(analytics_repo.suspiciousSeries(
        all, storage::AnalyticsBucket::hour, &series, &err));
    BOOST_TEST(!series.empty());
    std::uint64_t series_sum = 0;
    for (const auto& p : series) {
        series_sum += p.count;
    }
    BOOST_TEST(series_sum == 2u);

    // Defect 5: per-link visitors (distinct visitors on the slug).
    storage::AnalyticsRange r_scope;
    r_scope.slug = "r";
    storage::VisitorPage visitors;
    BOOST_REQUIRE(analytics_repo.linkVisitors(r_scope, 0, 50, &visitors, &err));
    BOOST_TEST(visitors.total == 2u);  // vis-s, vis-bot
    BOOST_TEST(visitors.items.size() == 2u);
    for (const auto& v : visitors.items) {
        BOOST_TEST(v.visitor_id.size() == 32u);  // surrogate id, never a hash
    }

    // Defect 6: per-slug counts follow the range. A window covering now reads
    // the real figures; a far-past window reads zero.
    std::map<std::string, storage::SlugIdentityCounts> counts;
    BOOST_REQUIRE(analytics_repo.perSlugCounts(all, {"r", "c"}, &counts, &err));
    BOOST_TEST(counts["r"].unique_visitors == 2u);
    BOOST_TEST(counts["r"].total_events == 6u);
    BOOST_TEST(counts["r"].suspicious_events == 2u);
    BOOST_TEST(counts["c"].unique_visitors == 2u);
    BOOST_TEST(counts["c"].suspicious_events == 0u);

    storage::AnalyticsRange past;
    past.from_epoch_seconds = k_now - 40LL * 86400;
    past.to_epoch_seconds = k_now - 34LL * 86400;
    std::map<std::string, storage::SlugIdentityCounts> past_counts;
    BOOST_REQUIRE(
        analytics_repo.perSlugCounts(past, {"r", "c"}, &past_counts, &err));
    BOOST_TEST(past_counts["r"].unique_visitors == 0u);
    BOOST_TEST(past_counts["r"].total_events == 0u);
    BOOST_TEST(past_counts["c"].unique_visitors == 0u);

    // The overview identity counts also follow the range (defect 6 for
    // overview).
    storage::IdentityCounts past_ids;
    BOOST_REQUIRE(analytics_repo.distinctIdentityCounts(past, &past_ids, &err));
    BOOST_TEST(past_ids.unique_visitor_profiles == 0u);
    BOOST_TEST(past_ids.unique_fingerprints == 0u);

    fs::remove(path);
}

BOOST_AUTO_TEST_SUITE_END()
