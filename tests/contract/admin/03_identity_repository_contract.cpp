#define BOOST_TEST_MODULE admin_identity_repository_contract
#include <boost/test/unit_test.hpp>

#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/storage/i_fingerprint_repository.hpp"
#include "url_shortener/storage/i_ip_address_repository.hpp"
#include "url_shortener/storage/i_tracking_event_repository.hpp"
#include "url_shortener/storage/i_visitor_profile_repository.hpp"
#include "url_shortener/storage/identity_id.hpp"
#include "url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_tracking_event_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp"
#include "url_shortener/storage/sql/sql_fingerprint_repository.hpp"
#include "url_shortener/storage/sql/sql_identity_schema.hpp"
#include "url_shortener/storage/sql/sql_ip_address_repository.hpp"
#include "url_shortener/storage/sql/sql_tracking_event_repository.hpp"
#include "url_shortener/storage/sql/sql_visitor_profile_repository.hpp"

// Test type: contract (the IVisitorProfileRepository + ITrackingEventRepository
//   ports, run against the in-memory and SQL (SQLite; Postgres when a DSN is
//   set) adapters).
// Scenario: Upsert + List (paging/sort/filter) + GetById + zero-state
//   ListRelated for visitor profiles; Insert + HasAny + exact PerSlugCounts for
//   tracking events. The same assertions must hold on every backend.
// Boundaries: null out-param, empty slug set, missing id, risk filter.
// On failure first check: the in-memory and SQL adapter implementations.

namespace storage = url_shortener::storage;
namespace sql = url_shortener::storage::sql;
using storage::generateIdentityId;

namespace
{

std::string freshSqlitePath()
{
    std::random_device device;
    const auto draw = (static_cast<unsigned long long>(device()) << 32U)
        ^ static_cast<unsigned long long>(device());
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "us_identity_contract_%llx.sqlite3",
                  draw);
    const std::string path =
        (std::filesystem::temp_directory_path() / buffer).string();
    soci::session s(soci::sqlite3, path);
    sql::SqlIdentitySchema::Bootstrap(s, false);
    return path;
}

struct VisitorHarness
{
    std::string name;
    std::function<std::shared_ptr<storage::IVisitorProfileRepository>()> make;
};

std::vector<VisitorHarness> visitorHarnesses()
{
    std::vector<VisitorHarness> out;
    out.push_back({"inmemory", []
                   {
                       return std::make_shared<
                           storage::InMemoryVisitorProfileRepository>();
                   }});
    out.push_back({"sqlite", []
                   {
                       return std::make_shared<sql::SqlVisitorProfileRepository>(
                           freshSqlitePath());
                   }});
    if (const char* dsn = std::getenv("URL_SHORTENER_TEST_POSTGRES_DSN")) {
        const std::string value(dsn);
        out.push_back({"postgres", [value]
                       {
                           return std::make_shared<
                               sql::SqlVisitorProfileRepository>(value);
                       }});
    }
    return out;
}

struct TrackingHarness
{
    std::string name;
    std::function<std::shared_ptr<storage::ITrackingEventRepository>()> make;
};

std::vector<TrackingHarness> trackingHarnesses()
{
    std::vector<TrackingHarness> out;
    out.push_back({"inmemory", []
                   {
                       return std::make_shared<
                           storage::InMemoryTrackingEventRepository>();
                   }});
    out.push_back({"sqlite", []
                   {
                       return std::make_shared<sql::SqlTrackingEventRepository>(
                           freshSqlitePath());
                   }});
    if (const char* dsn = std::getenv("URL_SHORTENER_TEST_POSTGRES_DSN")) {
        const std::string value(dsn);
        out.push_back({"postgres", [value]
                       {
                           return std::make_shared<
                               sql::SqlTrackingEventRepository>(value);
                       }});
    }
    return out;
}

storage::VisitorProfileRecord profile(const std::string& id, long long last_seen,
                                      const std::string& risk)
{
    storage::VisitorProfileRecord v;
    v.id = id;
    v.last_seen_at = last_seen;
    v.first_seen_at = 10;
    v.redirect_count = 1;
    v.current_risk_level = risk;
    return v;
}

struct FingerprintHarness
{
    std::string name;
    std::function<std::shared_ptr<storage::IFingerprintRepository>()> make;
};

std::vector<FingerprintHarness> fingerprintHarnesses()
{
    std::vector<FingerprintHarness> out;
    out.push_back({"inmemory", []
                   {
                       return std::make_shared<
                           storage::InMemoryFingerprintRepository>();
                   }});
    out.push_back({"sqlite", []
                   {
                       return std::make_shared<sql::SqlFingerprintRepository>(
                           freshSqlitePath());
                   }});
    if (const char* dsn = std::getenv("URL_SHORTENER_TEST_POSTGRES_DSN")) {
        const std::string value(dsn);
        out.push_back({"postgres", [value]
                       {
                           return std::make_shared<sql::SqlFingerprintRepository>(
                               value);
                       }});
    }
    return out;
}

struct IpHarness
{
    std::string name;
    std::function<std::shared_ptr<storage::IIpAddressRepository>()> make;
};

std::vector<IpHarness> ipHarnesses()
{
    std::vector<IpHarness> out;
    out.push_back({"inmemory", []
                   {
                       return std::make_shared<
                           storage::InMemoryIpAddressRepository>();
                   }});
    out.push_back({"sqlite", []
                   {
                       return std::make_shared<sql::SqlIpAddressRepository>(
                           freshSqlitePath());
                   }});
    if (const char* dsn = std::getenv("URL_SHORTENER_TEST_POSTGRES_DSN")) {
        const std::string value(dsn);
        out.push_back({"postgres", [value]
                       {
                           return std::make_shared<sql::SqlIpAddressRepository>(
                               value);
                       }});
    }
    return out;
}

}  // namespace

BOOST_AUTO_TEST_CASE(visitor_upsert_list_get_and_zero_state_related)
{
    for (const VisitorHarness& h : visitorHarnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        const std::string a = generateIdentityId();
        const std::string b = generateIdentityId();
        std::string error;
        BOOST_REQUIRE(repo->Upsert(profile(a, 100, "low"), &error));
        BOOST_REQUIRE(repo->Upsert(profile(b, 200, "high"), &error));

        storage::VisitorListQuery q;
        storage::VisitorListPage page;
        BOOST_REQUIRE(repo->List(q, &page, &error));
        BOOST_TEST(page.total == 2u);
        BOOST_REQUIRE(page.items.size() == 2u);
        // Default last_seen_at desc: b (200) first.
        BOOST_TEST(page.items[0].id == b);

        // Exact-match risk filter.
        storage::VisitorListQuery hq;
        hq.risk_level = "high";
        storage::VisitorListPage hp;
        BOOST_REQUIRE(repo->List(hq, &hp, &error));
        BOOST_TEST(hp.total == 1u);
        BOOST_REQUIRE(hp.items.size() == 1u);
        BOOST_TEST(hp.items[0].id == b);

        storage::VisitorProfileRecord got;
        bool found = false;
        BOOST_REQUIRE(repo->GetById(a, &got, &found, &error));
        BOOST_TEST(found);
        BOOST_TEST(got.id == a);

        BOOST_REQUIRE(repo->GetById(generateIdentityId(), &got, &found, &error));
        BOOST_TEST(!found);

        storage::VisitorRelatedPage rel;
        BOOST_REQUIRE(repo->ListRelated(a, storage::VisitorRelation::fingerprints,
                                        0, 50, &rel, &error));
        BOOST_TEST(rel.total == 0u);
        BOOST_TEST(rel.fingerprints.empty());

        BOOST_TEST(!repo->List(q, nullptr, &error));
    }
}

BOOST_AUTO_TEST_CASE(visitor_bump_counters_is_atomic_increment)
{
    for (const VisitorHarness& h : visitorHarnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        const std::string a = generateIdentityId();
        std::string error;
        storage::VisitorProfileRecord seed = profile(a, 100, "low");
        seed.redirect_count = 1;
        seed.known_fingerprint_count = 1;
        seed.known_ip_count = 1;
        seed.regeneration_attempt_count = 0;
        BOOST_REQUIRE(repo->Upsert(seed, &error));

        storage::VisitorCounterDelta delta;
        delta.redirect_count = 2;
        delta.known_fingerprint_count = 1;
        delta.known_ip_count = 3;
        delta.regeneration_attempt_count = 5;
        delta.last_seen_at = 500;  // newer than the seeded 100 -> advances
        bool found = false;
        BOOST_REQUIRE(repo->BumpCounters(a, delta, &found, &error));
        BOOST_TEST(found);

        // A second bump accumulates (never clobbers).
        BOOST_REQUIRE(repo->BumpCounters(a, delta, &found, &error));
        BOOST_TEST(found);

        storage::VisitorProfileRecord got;
        BOOST_REQUIRE(repo->GetById(a, &got, &found, &error));
        BOOST_REQUIRE(found);
        BOOST_TEST(got.redirect_count == 5u);               // 1 + 2 + 2
        BOOST_TEST(got.known_fingerprint_count == 3u);      // 1 + 1 + 1
        BOOST_TEST(got.known_ip_count == 7u);               // 1 + 3 + 3
        BOOST_TEST(got.regeneration_attempt_count == 10u);  // 0 + 5 + 5
        BOOST_TEST(got.last_seen_at == 500);                // advanced once
        // Risk columns are never written by a bump (T-180).
        BOOST_TEST(got.current_risk_score == 0u);
        BOOST_TEST(got.current_risk_level == "low");

        // A stale (older) last_seen_at never moves the clock backwards.
        storage::VisitorCounterDelta older;
        older.last_seen_at = 200;
        BOOST_REQUIRE(repo->BumpCounters(a, older, &found, &error));
        BOOST_REQUIRE(repo->GetById(a, &got, &found, &error));
        BOOST_TEST(got.last_seen_at == 500);

        // Bumping a missing row is a success with found=false and no write.
        BOOST_REQUIRE(
            repo->BumpCounters(generateIdentityId(), delta, &found, &error));
        BOOST_TEST(!found);

        // A null found out-param and an empty id are rejected.
        BOOST_TEST(!repo->BumpCounters(a, delta, nullptr, &error));
        BOOST_TEST(!repo->BumpCounters(std::string(), delta, &found, &error));
    }
}

BOOST_AUTO_TEST_CASE(tracking_insert_hasany_and_per_slug_counts)
{
    for (const TrackingHarness& h : trackingHarnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        std::string error;

        bool any = true;
        BOOST_REQUIRE(repo->HasAny(&any, &error));
        BOOST_TEST(any == false);

        const std::string v1 = generateIdentityId();
        const std::string v2 = generateIdentityId();
        const std::string ip1 = generateIdentityId();
        storage::TrackingEventRecord e;
        e.id = generateIdentityId();
        e.slug = "abx";
        e.visitor_profile_id = v1;
        e.ip_id = ip1;
        e.risk_level = "low";
        e.occurred_at = 1000;
        BOOST_REQUIRE(repo->Insert(e, &error));
        e.id = generateIdentityId();
        e.visitor_profile_id = v2;
        e.risk_level = "high";
        e.occurred_at = 2000;
        BOOST_REQUIRE(repo->Insert(e, &error));

        BOOST_REQUIRE(repo->HasAny(&any, &error));
        BOOST_TEST(any == true);

        std::map<std::string, storage::SlugIdentityCounts> counts;
        BOOST_REQUIRE(repo->PerSlugCounts(storage::AnalyticsRange {},
                                          {"abx", "nope"}, &counts, &error));
        BOOST_TEST(counts.size() == 2u);
        BOOST_TEST(counts["abx"].unique_visitors == 2u);
        BOOST_TEST(counts["abx"].unique_ips == 1u);
        BOOST_TEST(counts["abx"].total_events == 2u);
        BOOST_TEST(counts["abx"].suspicious_events == 1u);
        BOOST_TEST(counts["nope"].unique_visitors == 0u);

        std::map<std::string, storage::SlugIdentityCounts> empty_out;
        BOOST_REQUIRE(repo->PerSlugCounts(storage::AnalyticsRange {}, {},
                                          &empty_out, &error));
        BOOST_TEST(empty_out.empty());

        BOOST_TEST(!repo->HasAny(nullptr, &error));
    }
}

BOOST_AUTO_TEST_CASE(fingerprint_upsert_list_get_signals_and_zero_state)
{
    for (const FingerprintHarness& h : fingerprintHarnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        std::string error;
        const std::string a = generateIdentityId();
        const std::string b = generateIdentityId();

        storage::FingerprintRecord fa;
        fa.id = a;
        fa.provider = "thumbmark";
        fa.confidence = 0.5;
        fa.last_seen_at = 100;
        fa.current_risk_level = "low";
        fa.fingerprint_hash = std::string(64, 'a');  // server-side join key
        fa.visitor_id_hash = std::string(64, 'b');
        BOOST_REQUIRE(repo->Upsert(fa, &error));

        storage::FingerprintRecord fb = fa;
        fb.id = b;
        fb.provider = "noop";
        fb.last_seen_at = 200;
        fb.current_risk_level = "high";
        fb.fingerprint_hash = std::string(64, 'c');
        BOOST_REQUIRE(repo->Upsert(fb, &error));

        storage::FingerprintListQuery q;
        storage::FingerprintListPage page;
        BOOST_REQUIRE(repo->List(q, &page, &error));
        BOOST_TEST(page.total == 2u);
        BOOST_REQUIRE(page.items.size() == 2u);
        // Default last_seen_at desc -> b first. Reads never surface a hash.
        BOOST_TEST(page.items[0].id == b);
        BOOST_TEST(page.items[0].fingerprint_hash.empty());
        BOOST_TEST(page.items[0].visitor_id_hash.empty());

        // Exact-match provider filter.
        storage::FingerprintListQuery pq;
        pq.provider = "noop";
        storage::FingerprintListPage pp;
        BOOST_REQUIRE(repo->List(pq, &pp, &error));
        BOOST_TEST(pp.total == 1u);
        BOOST_REQUIRE(pp.items.size() == 1u);
        BOOST_TEST(pp.items[0].id == b);

        storage::FingerprintRecord got;
        bool found = false;
        BOOST_REQUIRE(repo->GetById(a, &got, &found, &error));
        BOOST_TEST(found);
        BOOST_TEST(got.id == a);
        BOOST_TEST(got.fingerprint_hash.empty());  // never read back (T-168)

        BOOST_REQUIRE(repo->GetById(generateIdentityId(), &got, &found, &error));
        BOOST_TEST(!found);

        // Signals: empty until appended, then read back.
        std::vector<storage::FingerprintSignal> signals;
        BOOST_REQUIRE(repo->ListSignals(a, &signals, &error));
        BOOST_TEST(signals.empty());
        storage::FingerprintSignal sig;
        sig.name = "browser_family";
        sig.value = "chrome";
        BOOST_REQUIRE(repo->AppendSignal(a, sig, 150, &error));
        BOOST_REQUIRE(repo->ListSignals(a, &signals, &error));
        BOOST_REQUIRE(signals.size() == 1u);
        BOOST_TEST(signals[0].name == "browser_family");
        BOOST_TEST(signals[0].value == "chrome");

        // RecordRegeneration succeeds (write-path pin for Task 06.0).
        BOOST_REQUIRE(repo->RecordRegeneration(generateIdentityId(), a, 160,
                                               &error));

        // Zero-state related for ips.
        storage::FingerprintRelatedPage rel;
        BOOST_REQUIRE(repo->ListRelated(a, storage::FingerprintRelation::ips, 0,
                                        50, &rel, &error));
        BOOST_TEST(rel.total == 0u);
        BOOST_TEST(rel.ips.empty());

        BOOST_TEST(!repo->List(q, nullptr, &error));
    }
}

BOOST_AUTO_TEST_CASE(ip_upsert_list_get_and_zero_state_related)
{
    for (const IpHarness& h : ipHarnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        std::string error;
        const std::string a = generateIdentityId();
        const std::string b = generateIdentityId();

        storage::IpRecord ia;
        ia.id = a;
        ia.ip_coarse = "203.0.113.0/24";  // RFC 5737
        ia.last_seen_at = 100;
        ia.current_risk_level = "low";
        ia.ip_hash = std::string(64, 'a');  // server-side join key
        BOOST_REQUIRE(repo->Upsert(ia, &error));

        storage::IpRecord ib = ia;
        ib.id = b;
        ib.ip_coarse = "2001:db8::/48";  // RFC 3849
        ib.last_seen_at = 200;
        ib.current_risk_level = "high";
        ib.ip_hash = std::string(64, 'c');
        BOOST_REQUIRE(repo->Upsert(ib, &error));

        storage::IpListQuery q;
        storage::IpListPage page;
        BOOST_REQUIRE(repo->List(q, &page, &error));
        BOOST_TEST(page.total == 2u);
        BOOST_REQUIRE(page.items.size() == 2u);
        BOOST_TEST(page.items[0].id == b);  // last_seen_at desc
        BOOST_TEST(page.items[0].ip_hash.empty());  // never read back (T-168)

        // Exact-match risk filter.
        storage::IpListQuery hq;
        hq.risk_level = "high";
        storage::IpListPage hp;
        BOOST_REQUIRE(repo->List(hq, &hp, &error));
        BOOST_TEST(hp.total == 1u);
        BOOST_REQUIRE(hp.items.size() == 1u);
        BOOST_TEST(hp.items[0].id == b);
        BOOST_TEST(hp.items[0].ip_coarse == "2001:db8::/48");

        storage::IpRecord got;
        bool found = false;
        BOOST_REQUIRE(repo->GetById(a, &got, &found, &error));
        BOOST_TEST(found);
        BOOST_TEST(got.id == a);
        BOOST_TEST(got.ip_coarse == "203.0.113.0/24");
        BOOST_TEST(got.ip_hash.empty());  // never read back (T-168/T-169)

        BOOST_REQUIRE(repo->GetById(generateIdentityId(), &got, &found, &error));
        BOOST_TEST(!found);

        storage::IpRelatedPage rel;
        BOOST_REQUIRE(repo->ListRelated(a, storage::IpRelation::fingerprints, 0,
                                        50, &rel, &error));
        BOOST_TEST(rel.total == 0u);
        BOOST_TEST(rel.fingerprints.empty());

        BOOST_TEST(!repo->List(q, nullptr, &error));
    }
}
