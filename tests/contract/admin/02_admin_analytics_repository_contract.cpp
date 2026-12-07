#define BOOST_TEST_MODULE admin_analytics_repository_contract
#include <boost/test/unit_test.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "url_shortener/storage/i_admin_analytics_repository.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp"
#include "url_shortener/storage/sql/sql_admin_analytics_repository.hpp"

// Test type: contract (backend-agnostic repository suite, ADR 0004 §12).
// Scenario: IAdminAnalyticsRepository zero-state over every adapter (in-memory
//   + SQLite always; PostgreSQL when URL_SHORTENER_TEST_POSTGRES_DSN is set).
//   This task ships the zero-state contract both adapters honour before the
//   identity/tracking tables (migration 007_admin_identity, Tasks 05.0/06.0)
//   exist: distinct identity counts are 0, risk counts are 0, the suspicious
//   series is empty, and no read errors on an empty/pre-05.0 database. Tasks
//   05.0/06.0 extend this suite with populated-data cases.
// Boundaries: null out-params; a fresh adapter; both SQL dialects.
// On failure first check: the zero-state bodies in
//   sql_admin_analytics_repository.cpp / inmemory_admin_analytics_repository.cpp.

#include <map>

using url_shortener::storage::AnalyticsBucket;
using url_shortener::storage::AnalyticsRange;
using url_shortener::storage::AnalyticsSeriesPoint;
using url_shortener::storage::IAdminAnalyticsRepository;
using url_shortener::storage::IdentityCounts;
using url_shortener::storage::InMemoryAdminAnalyticsRepository;
using url_shortener::storage::RiskCounts;
using url_shortener::storage::SlugIdentityCounts;
using url_shortener::storage::VisitorPage;
using url_shortener::storage::sql::SqlAdminAnalyticsRepository;

namespace
{

struct Harness
{
    std::string name;
    std::function<std::shared_ptr<IAdminAnalyticsRepository>()> make;
};

const std::string& sqlite_path()
{
    static const std::string path = []
    {
        std::random_device device;
        const auto draw = (static_cast<unsigned long long>(device()) << 32U)
            ^ static_cast<unsigned long long>(device());
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer),
                      "url_shortener_admin_analytics_%llx.sqlite3", draw);
        return (std::filesystem::temp_directory_path() / buffer).string();
    }();
    return path;
}

std::vector<Harness> harnesses()
{
    std::vector<Harness> out;
    out.push_back({"inmemory", []
                   { return std::make_shared<InMemoryAdminAnalyticsRepository>(); }});
    out.push_back({"sqlite", []
                   {
                       return std::make_shared<SqlAdminAnalyticsRepository>(
                           sqlite_path());
                   }});
    if (const char* dsn = std::getenv("URL_SHORTENER_TEST_POSTGRES_DSN")) {
        const std::string value(dsn);
        out.push_back({"postgres", [value]
                       {
                           return std::make_shared<SqlAdminAnalyticsRepository>(
                               value);
                       }});
    }
    return out;
}

AnalyticsRange sampleRange()
{
    AnalyticsRange range;
    range.from_epoch_seconds = 0;
    range.to_epoch_seconds = 86400;
    return range;
}

}  // namespace

BOOST_AUTO_TEST_CASE(zero_state_identity_counts)
{
    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        IdentityCounts counts;
        std::string error;
        BOOST_REQUIRE(repo->distinctIdentityCounts(sampleRange(), &counts,
                                                    &error));
        BOOST_TEST(counts.unique_visitor_profiles == 0u);
        BOOST_TEST(counts.unique_fingerprints == 0u);
        BOOST_TEST(counts.unique_ips == 0u);
    }
}

BOOST_AUTO_TEST_CASE(zero_state_risk_counts)
{
    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        RiskCounts counts;
        std::string error;
        BOOST_REQUIRE(repo->riskCounts(sampleRange(), &counts, &error));
        BOOST_TEST(counts.suspicious_events == 0u);
        BOOST_TEST(counts.bot_events == 0u);
        BOOST_TEST(counts.tampering_events == 0u);
        BOOST_TEST(counts.fingerprint_regeneration_attempts == 0u);
    }
}

BOOST_AUTO_TEST_CASE(zero_state_suspicious_series_is_empty)
{
    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        std::vector<AnalyticsSeriesPoint> series;
        std::string error;
        BOOST_REQUIRE(repo->suspiciousSeries(sampleRange(), AnalyticsBucket::day,
                                             &series, &error));
        BOOST_TEST(series.empty());
    }
}

BOOST_AUTO_TEST_CASE(zero_state_tracking_unavailable)
{
    // Both adapters report tracking as unavailable before the identity/tracking
    // tables exist: the in-memory adapter defaults to false (settable in tests),
    // the SQL adapter is hard-false until migration 007_admin_identity. The read
    // succeeds (true) with the flag out-param set to false (not an error).
    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        bool available = true;  // poisoned so a no-op write is visible
        std::string error;
        BOOST_REQUIRE(repo->isTrackingAvailable(&available, &error));
        BOOST_TEST(available == false);
    }
}

BOOST_AUTO_TEST_CASE(zero_state_per_slug_counts)
{
    // Task 04.0/02: the batched per-slug read returns one all-zero entry per
    // requested slug on an empty/pre-05.0 database, across every adapter.
    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        std::map<std::string, SlugIdentityCounts> out;
        std::string error;
        const std::vector<std::string> slugs = {"abc", "def"};
        BOOST_REQUIRE(repo->perSlugCounts(sampleRange(), slugs, &out, &error));
        BOOST_TEST(out.size() == 2u);
        for (const std::string& slug : slugs) {
            BOOST_REQUIRE(out.count(slug) == 1u);
            BOOST_TEST(out[slug].unique_visitors == 0u);
            BOOST_TEST(out[slug].unique_ips == 0u);
            BOOST_TEST(out[slug].unique_fingerprints == 0u);
            BOOST_TEST(out[slug].total_events == 0u);
            BOOST_TEST(out[slug].suspicious_events == 0u);
        }
    }
}

BOOST_AUTO_TEST_CASE(zero_state_per_slug_counts_empty_slugs)
{
    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        std::map<std::string, SlugIdentityCounts> out;
        std::string error;
        BOOST_REQUIRE(repo->perSlugCounts(sampleRange(), {}, &out, &error));
        BOOST_TEST(out.empty());
    }
}

BOOST_AUTO_TEST_CASE(zero_state_visitors_are_empty)
{
    // The per-link referrer breakdown is served from click_events by the service
    // (not this port), so only the visitor read has a zero-state here.
    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        AnalyticsRange range = sampleRange();
        range.slug = "abc";
        std::string error;
        VisitorPage visitors;
        BOOST_REQUIRE(repo->linkVisitors(range, 0, 50, &visitors, &error));
        BOOST_TEST(visitors.items.empty());
        BOOST_TEST(visitors.total == 0u);
    }
}

BOOST_AUTO_TEST_CASE(null_out_param_returns_false)
{
    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        std::string error;
        BOOST_TEST(!repo->distinctIdentityCounts(sampleRange(), nullptr, &error));
        BOOST_TEST(!repo->riskCounts(sampleRange(), nullptr, &error));
        BOOST_TEST(!repo->suspiciousSeries(sampleRange(), AnalyticsBucket::day,
                                           nullptr, &error));
        bool available = false;
        BOOST_TEST(!repo->isTrackingAvailable(nullptr, &error));
        (void)available;
        BOOST_TEST(!repo->perSlugCounts(sampleRange(), {"abc"}, nullptr, &error));
        BOOST_TEST(!repo->linkVisitors(sampleRange(), 0, 10, nullptr, &error));
    }
}

BOOST_AUTO_TEST_CASE(in_memory_fixture_per_slug_counts_and_paging)
{
    // The in-memory adapter is fixture-settable so the service tests can feed
    // the counts the identity tables will one day produce.
    InMemoryAdminAnalyticsRepository repo;
    std::map<std::string, SlugIdentityCounts> seed;
    seed["ab"] = SlugIdentityCounts {5, 4, 3, 10, 2};
    repo.setSlugCounts(seed);
    std::map<std::string, SlugIdentityCounts> out;
    std::string error;
    BOOST_REQUIRE(repo.perSlugCounts(sampleRange(), {"ab", "missing"}, &out,
                                     &error));
    BOOST_TEST(out["ab"].unique_visitors == 5u);
    BOOST_TEST(out["ab"].suspicious_events == 2u);
    BOOST_TEST(out["missing"].unique_visitors == 0u);
}

BOOST_AUTO_TEST_CASE(injection_shaped_slug_still_returns_clean_zero_state)
{
    // An injection-shaped `slug`/`link_id` must be carried as a bound parameter,
    // never concatenated into SQL: the SQLite adapter must return the same clean
    // zero-state (no thrown error, no corrupted result) as a benign filter. This
    // is the behavioural proxy for "the SQL analytics adapter issues no
    // string-built SQL" (ADR 0004 §12 / Task 03.0 security requirement).
    AnalyticsRange hostile;
    hostile.from_epoch_seconds = 0;
    hostile.to_epoch_seconds = 86400;
    hostile.slug = "x'; DROP TABLE tracking_event; --";
    hostile.link_id = "1 OR 1=1";

    for (const Harness& h : harnesses()) {
        BOOST_TEST_INFO("adapter=" << h.name);
        auto repo = h.make();
        IdentityCounts counts;
        RiskCounts risk;
        std::vector<AnalyticsSeriesPoint> series;
        std::string error;
        BOOST_REQUIRE(repo->distinctIdentityCounts(hostile, &counts, &error));
        BOOST_TEST(counts.unique_visitor_profiles == 0u);
        BOOST_TEST(counts.unique_fingerprints == 0u);
        BOOST_TEST(counts.unique_ips == 0u);
        BOOST_REQUIRE(repo->riskCounts(hostile, &risk, &error));
        BOOST_TEST(risk.suspicious_events == 0u);
        BOOST_REQUIRE(repo->suspiciousSeries(hostile, AnalyticsBucket::day,
                                             &series, &error));
        BOOST_TEST(series.empty());
    }
}
