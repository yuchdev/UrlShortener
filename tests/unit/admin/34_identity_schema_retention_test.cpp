#define BOOST_TEST_MODULE admin_identity_schema_retention
#include <cstdio>
#include <filesystem>
#include <random>
#include <string>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/service/identity_retention_job.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/storage/identity_id.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"
#include "url_shortener/storage/sql/sql_admin_analytics_repository.hpp"
#include "url_shortener/storage/sql/sql_identity_schema.hpp"
#include "url_shortener/storage/sql/sql_tracking_event_repository.hpp"
#include "url_shortener/storage/sql/sql_visitor_profile_repository.hpp"

// Test type: unit/integration (the SQLite identity schema bootstrap + the
//   time-based retention job + the real tracking availability/per-slug probes).
// Scenario: bootstrap 007_admin_identity idempotently (re-runnable), insert
//   tracking rows and observe isTrackingAvailable flip false->true and
//   perSlugCounts become real (T-173), and run IdentityRetentionJob to delete
//   aged tracking rows while retaining the visitor_profile summary (T-179).
// Boundaries: idempotent re-bootstrap, below-floor disable, summary retention.
// On failure first check: sql_identity_schema.cpp,
// sql_tracking_event_repository
//   .cpp, identity_retention_job.cpp.

namespace sql = url_shortener::storage::sql;
using url_shortener::admin::IdentityRetentionJob;
using url_shortener::admin::IdentityRetentionResult;
using url_shortener::admin::PersistentAuditSink;
using url_shortener::storage::generateIdentityId;
using url_shortener::storage::SlugIdentityCounts;
using url_shortener::storage::TrackingEventRecord;
using url_shortener::storage::VisitorProfileRecord;
using url_shortener::storage::inmemory::InMemoryAdminAuditRepository;

namespace
{

std::string tempDbPath()
{
    std::random_device device;
    const auto draw = (static_cast<unsigned long long>(device()) << 32U)
        ^ static_cast<unsigned long long>(device());
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "us_identity_%llx.sqlite3", draw);
    return (std::filesystem::temp_directory_path() / buffer).string();
}

TrackingEventRecord event(const std::string& slug,
                          const std::string& visitor,
                          const std::string& ip,
                          const std::string& risk,
                          long long occurred_at)
{
    TrackingEventRecord e;
    e.id = generateIdentityId();
    e.slug = slug;
    e.visitor_profile_id = visitor;
    e.ip_id = ip;
    e.fingerprint_id = generateIdentityId();
    e.risk_level = risk;
    e.occurred_at = occurred_at;
    return e;
}

}  // namespace

BOOST_AUTO_TEST_CASE(bootstrap_is_idempotent)
{
    const std::string path = tempDbPath();
    {
        soci::session s(soci::sqlite3, path);
        // Running twice must not error (CREATE ... IF NOT EXISTS).
        sql::SqlIdentitySchema::Bootstrap(s, false);
        sql::SqlIdentitySchema::Bootstrap(s, false);
        long long count = 0;
        s << "SELECT COUNT(*) FROM tracking_event", soci::into(count);
        BOOST_TEST(count == 0);
    }
    std::filesystem::remove(path);
}

BOOST_AUTO_TEST_CASE(tracking_availability_and_counts_become_real)
{
    const std::string path = tempDbPath();
    {
        soci::session s(soci::sqlite3, path);
        sql::SqlIdentitySchema::Bootstrap(s, false);
    }
    sql::SqlTrackingEventRepository tracking(path);
    sql::SqlAdminAnalyticsRepository analytics(path);

    bool available = true;
    std::string error;
    BOOST_REQUIRE(analytics.isTrackingAvailable(&available, &error));
    BOOST_TEST(available == false);  // schema present, no rows

    // Insert two events for "abx" (two distinct visitors, one suspicious).
    const std::string v1 = generateIdentityId();
    const std::string v2 = generateIdentityId();
    const std::string ip1 = generateIdentityId();
    BOOST_REQUIRE(tracking.Insert(event("abx", v1, ip1, "low", 1000), &error));
    BOOST_REQUIRE(tracking.Insert(event("abx", v2, ip1, "high", 2000), &error));

    available = false;
    BOOST_REQUIRE(analytics.isTrackingAvailable(&available, &error));
    BOOST_TEST(available == true);  // >=1 row now

    std::map<std::string, SlugIdentityCounts> counts;
    BOOST_REQUIRE(
        analytics.perSlugCounts({}, {"abx", "other"}, &counts, &error));
    BOOST_TEST(counts["abx"].unique_visitors == 2u);
    BOOST_TEST(counts["abx"].unique_ips == 1u);
    BOOST_TEST(counts["abx"].total_events == 2u);
    BOOST_TEST(counts["abx"].suspicious_events == 1u);
    BOOST_TEST(counts["other"].unique_visitors == 0u);

    std::filesystem::remove(path);
}

BOOST_AUTO_TEST_CASE(retention_deletes_aged_tracking_keeps_summaries)
{
    const std::string path = tempDbPath();
    {
        soci::session s(soci::sqlite3, path);
        sql::SqlIdentitySchema::Bootstrap(s, false);
    }
    sql::SqlTrackingEventRepository tracking(path);
    sql::SqlVisitorProfileRepository visitors(path);
    std::string error;

    // A retained visitor summary.
    VisitorProfileRecord profile;
    profile.id = generateIdentityId();
    profile.last_seen_at = 100;
    BOOST_REQUIRE(visitors.Upsert(profile, &error));

    const long long now = 100000000;  // fixed "now"
    const long long day = 86400;
    // Old (120 days) + recent (1 day) events.
    BOOST_REQUIRE(tracking.Insert(event("abx",
                                        generateIdentityId(),
                                        generateIdentityId(),
                                        "low",
                                        now - 120 * day),
                                  &error));
    BOOST_REQUIRE(tracking.Insert(event("abx",
                                        generateIdentityId(),
                                        generateIdentityId(),
                                        "low",
                                        now - 1 * day),
                                  &error));

    InMemoryAdminAuditRepository audit;
    PersistentAuditSink sink(audit,
                             url_shortener::observability::Logger("test"));
    // 90-day retention, injected clock pinned at `now`, batch of 10.
    IdentityRetentionJob job(
        path,
        sink,
        90,
        10,
        [now] { return now; },
        url_shortener::observability::Logger("test"));
    const IdentityRetentionResult result = job.Run();
    BOOST_TEST(result.enabled);
    BOOST_TEST(result.tracking_deleted == 1u);  // the 120-day row only

    // The recent event survives; the visitor summary is retained.
    soci::session s(soci::sqlite3, path);
    long long remaining = 0;
    s << "SELECT COUNT(*) FROM tracking_event", soci::into(remaining);
    BOOST_TEST(remaining == 1);
    long long profiles = 0;
    s << "SELECT COUNT(*) FROM visitor_profile", soci::into(profiles);
    BOOST_TEST(profiles == 1);

    std::filesystem::remove(path);
}

BOOST_AUTO_TEST_CASE(retention_disabled_below_floor_is_noop)
{
    const std::string path = tempDbPath();
    {
        soci::session s(soci::sqlite3, path);
        sql::SqlIdentitySchema::Bootstrap(s, false);
    }
    InMemoryAdminAuditRepository audit;
    PersistentAuditSink sink(audit,
                             url_shortener::observability::Logger("test"));
    // A non-positive window defensively disables the pass (defense in depth;
    // the CLI floor of 7 normally refuses this at startup).
    IdentityRetentionJob job(
        path,
        sink,
        0,
        10,
        [] { return 1000LL; },
        url_shortener::observability::Logger("test"));
    const IdentityRetentionResult result = job.Run();
    BOOST_TEST(!result.enabled);
    BOOST_TEST(result.tracking_deleted == 0u);
    std::filesystem::remove(path);
}
