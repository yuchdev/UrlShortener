// admin__04 (contract) - the tracking write path persists identically on every
// identity backend (Task 06.0 subtask 06; ADR 0004 §12).
//
// Type: contract (the TrackingIngestWorker write path -
// ITrackingEventRepository
// ::Insert + identity Upsert/BumpCounters/AppendSignal - run end to end over
// the in-memory and SQL (SQLite; Postgres when a DSN is set) identity
// adapters). Scenario: one well-formed ingest item for a live slug produces, on
// EVERY backend: exactly one visitor / fingerprint / ip / tracking_event row;
// the tracking_event carries the fields the explorer related-lists read (slug,
// occurred_at, risk_level, origin-only referrer) and the three surrogate links;
// the same event is reachable by traversing visitor->events,
// fingerprint->events, and ip->events. Boundaries: first sighting; origin-only
// referrer; surrogate ids (never a hash) on the join row. On failure first
// check: the per-item persist in TrackingIngestWorker::process_one and the
// ListRelated(events) implementations.

#define BOOST_TEST_MODULE tracking_event_write_contract
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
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
#include "url_shortener/storage/i_fingerprint_repository.hpp"
#include "url_shortener/storage/i_ip_address_repository.hpp"
#include "url_shortener/storage/i_tracking_event_repository.hpp"
#include "url_shortener/storage/i_visitor_profile_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_tracking_event_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp"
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

std::string freshSqlitePath()
{
    std::random_device device;
    const auto draw = (static_cast<unsigned long long>(device()) << 32U)
        ^ static_cast<unsigned long long>(device());
    char buffer[64];
    std::snprintf(
        buffer, sizeof(buffer), "us_tracking_write_%llx.sqlite3", draw);
    const std::string path = (fs::temp_directory_path() / buffer).string();
    soci::session s(soci::sqlite3, path);
    sql::SqlIdentitySchema::Bootstrap(s, false);
    return path;
}

/// @brief The four identity repositories for one backend, kept alive together
/// so the worker can borrow them by reference.
struct Backend
{
    std::string name;
    std::shared_ptr<storage::IVisitorProfileRepository> visitors;
    std::shared_ptr<storage::IFingerprintRepository> fingerprints;
    std::shared_ptr<storage::IIpAddressRepository> ips;
    std::shared_ptr<storage::ITrackingEventRepository> events;
};

std::vector<Backend> backends()
{
    std::vector<Backend> out;

    Backend mem;
    mem.name = "inmemory";
    mem.visitors =
        std::make_shared<storage::InMemoryVisitorProfileRepository>();
    mem.fingerprints =
        std::make_shared<storage::InMemoryFingerprintRepository>();
    mem.ips = std::make_shared<storage::InMemoryIpAddressRepository>();
    mem.events = std::make_shared<storage::InMemoryTrackingEventRepository>();
    out.push_back(std::move(mem));

    const std::string path = freshSqlitePath();
    Backend lite;
    lite.name = "sqlite";
    lite.visitors = std::make_shared<sql::SqlVisitorProfileRepository>(path);
    lite.fingerprints = std::make_shared<sql::SqlFingerprintRepository>(path);
    lite.ips = std::make_shared<sql::SqlIpAddressRepository>(path);
    lite.events = std::make_shared<sql::SqlTrackingEventRepository>(path);
    out.push_back(std::move(lite));

    if (const char* dsn = std::getenv("URL_SHORTENER_TEST_POSTGRES_DSN")) {
        const std::string value(dsn);
        Backend pg;
        pg.name = "postgres";
        pg.visitors = std::make_shared<sql::SqlVisitorProfileRepository>(value);
        pg.fingerprints =
            std::make_shared<sql::SqlFingerprintRepository>(value);
        pg.ips = std::make_shared<sql::SqlIpAddressRepository>(value);
        pg.events = std::make_shared<sql::SqlTrackingEventRepository>(value);
        out.push_back(std::move(pg));
    }
    return out;
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_event_write_contract)

// Scenario: one ingest item for a live slug persists one row per identity table
//   and a tracking_event carrying the explorer-read fields + surrogate links,
//   on every backend; the event is reachable from all three identity
//   traversals.
BOOST_AUTO_TEST_CASE(write_path_persists_identically_on_every_backend)
{
    for (Backend& b : backends()) {
        BOOST_TEST_INFO("adapter=" << b.name);
        analytics::IdentityHasher hasher {"contract-identity-salt"};
        fingerprint::FingerprintNormalizer normalizer;
        fingerprint::SuspicionAnalyzer analyzer {
            fingerprint::RiskThresholds {}};
        FakeLinkStore links;
        links.addLive("promo", "link-promo");
        ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
        tracking::BoundedTrackingQueue queue {16};

        queue.try_enqueue(makeItem(
            "promo",
            "thumbmark",
            makePayload(
                "vis-contract", "fp-contract", "\"browser_family\":\"Chrome\""),
            "203.0.113.5",
            "https://ref.example.com/landing?token=abc"));

        {
            tracking::TrackingIngestWorker worker {
                queue,
                *b.visitors,
                *b.fingerprints,
                *b.ips,
                *b.events,
                hasher,
                normalizer,
                analyzer,
                links,
                clock,
                16,
                std::chrono::milliseconds(5)};
            worker.flush_once();
            BOOST_TEST(worker.metrics().written.load() == 1u);
        }

        std::string err;

        // Exactly one row per identity table + one tracking event.
        storage::VisitorListPage vpage;
        BOOST_REQUIRE(
            b.visitors->List(storage::VisitorListQuery {}, &vpage, &err));
        BOOST_TEST(vpage.total == 1u);
        BOOST_REQUIRE(!vpage.items.empty());
        const std::string visitor_id = vpage.items[0].id;

        storage::FingerprintListPage fpage;
        BOOST_REQUIRE(b.fingerprints->List(
            storage::FingerprintListQuery {}, &fpage, &err));
        BOOST_TEST(fpage.total == 1u);
        BOOST_REQUIRE(!fpage.items.empty());
        const std::string fingerprint_id = fpage.items[0].id;

        storage::IpListPage ipage;
        BOOST_REQUIRE(b.ips->List(storage::IpListQuery {}, &ipage, &err));
        BOOST_TEST(ipage.total == 1u);
        BOOST_REQUIRE(!ipage.items.empty());
        const std::string ip_id = ipage.items[0].id;

        bool any = false;
        BOOST_REQUIRE(b.events->HasAny(&any, &err));
        BOOST_TEST(any);

        // Surrogate ids are 32-hex opaque ids, never a hash.
        BOOST_TEST(visitor_id.size() == 32u);
        BOOST_TEST(fingerprint_id.size() == 32u);
        BOOST_TEST(ip_id.size() == 32u);

        // The per-slug identity counts (behind analytics.links) read the real
        // event on EVERY backend: one event, one distinct visitor, one distinct
        // IP, zero suspicious (benign payload -> low risk).
        std::map<std::string, storage::SlugIdentityCounts> counts;
        // All-time range (from=0, to=0 → unbounded above).
        BOOST_REQUIRE(b.events->PerSlugCounts(
            storage::AnalyticsRange {}, {"promo"}, &counts, &err));
        BOOST_TEST(counts["promo"].total_events == 1u);
        BOOST_TEST(counts["promo"].unique_visitors == 1u);
        BOOST_TEST(counts["promo"].unique_ips == 1u);
        BOOST_TEST(counts["promo"].suspicious_events == 0u);

        // Field-level check that every stored tracking_event carries the fields
        // the explorer related-lists read (slug, occurred_at, risk_level,
        // origin-only referrer) and the three surrogate links. The in-memory
        // adapters are independent objects (no cross-repo join), so the row is
        // read directly there; the SQL adapters share one file, so the same row
        // is read through the visitor/fingerprint/ip -> events join traversals,
        // which also proves the surrogate links resolve.
        if (auto* mem = dynamic_cast<storage::InMemoryTrackingEventRepository*>(
                b.events.get()))
        {
            const auto rows = mem->events();
            BOOST_REQUIRE(rows.size() == 1u);
            BOOST_TEST(rows[0].slug == "promo");
            BOOST_TEST(rows[0].link_id == "link-promo");
            BOOST_TEST(rows[0].occurred_at == 1700000000);
            BOOST_TEST(rows[0].risk_level == "low");
            BOOST_TEST(rows[0].referrer_bounded == "https://ref.example.com");
            BOOST_TEST(rows[0].visitor_profile_id == visitor_id);
            BOOST_TEST(rows[0].fingerprint_id == fingerprint_id);
            BOOST_TEST(rows[0].ip_id == ip_id);
        }
        else {
            storage::VisitorRelatedPage vrel;
            BOOST_REQUIRE(
                b.visitors->ListRelated(visitor_id,
                                        storage::VisitorRelation::events,
                                        0,
                                        50,
                                        &vrel,
                                        &err));
            BOOST_TEST(vrel.total == 1u);
            BOOST_REQUIRE(vrel.events.size() == 1u);
            BOOST_TEST(vrel.events[0].slug == "promo");
            BOOST_TEST(vrel.events[0].occurred_at == 1700000000);
            BOOST_TEST(vrel.events[0].risk_level == "low");
            BOOST_TEST(vrel.events[0].referrer == "https://ref.example.com");

            storage::FingerprintRelatedPage frel;
            BOOST_REQUIRE(b.fingerprints->ListRelated(
                fingerprint_id,
                storage::FingerprintRelation::events,
                0,
                50,
                &frel,
                &err));
            BOOST_TEST(frel.total == 1u);
            BOOST_REQUIRE(frel.events.size() == 1u);
            BOOST_TEST(frel.events[0].slug == "promo");

            storage::IpRelatedPage irel;
            BOOST_REQUIRE(b.ips->ListRelated(
                ip_id, storage::IpRelation::events, 0, 50, &irel, &err));
            BOOST_TEST(irel.total == 1u);
            BOOST_REQUIRE(irel.events.size() == 1u);
            BOOST_TEST(irel.events[0].slug == "promo");
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()
