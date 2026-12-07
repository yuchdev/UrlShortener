#define BOOST_TEST_MODULE admin_url_pairs_sql_injection_test
#include <boost/test/unit_test.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <url_shortener/app/expiring_link_cache.hpp>
#include <url_shortener/app/link_command_service.hpp>
#include <url_shortener/app/link_lister.hpp>
#include <url_shortener/app/repository_link_lister.hpp>
#include <url_shortener/app/repository_link_store.hpp>
#include <url_shortener/core/clock.hpp>
#include <url_shortener/storage/errors/repo_error.hpp>
#include <url_shortener/storage/i_metadata_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_metadata_repository.hpp>
#include <url_shortener/storage/models/create_link_request.hpp>
#include <url_shortener/storage/sql/sql_backend_kind.hpp>
#include <url_shortener/storage/sql/sql_connection_config.hpp>
#include <url_shortener/storage/sql/sql_metadata_repository.hpp>
#include <url_shortener/storage/sql/sql_metadata_row_mapper.hpp>
#include <url_shortener/storage/sqlite/sqlite_session_factory.hpp>
#include <url_shortener/storage/sqlite/sqlite_sql_dialect.hpp>

#include "../../unit/app/app_test_fakes.hpp"

// Test type: integration (the admin url-pairs list filter path against the real
// link stores - in-memory and SQLite).
// Scenario: the q/tag/campaign filters the admin url-pairs route forwards into
// link.list must never permit SQL injection into the SQLite backend (ADR 0004
// §7; the route itself is a thin adapter - the injection-prone surface is the
// repository's query builder, exercised here directly through the same
// RepositoryLinkLister the admin runtime uses). Classic injection payloads must
// return zero/normal rows, and the `links` table must be intact afterwards.
// Boundaries: `' OR '1'='1`, `'; DROP TABLE links;--`, `%`, `_`, `" OR "` in q,
// tag and campaign; run against both the in-memory and SQLite repositories.
// On failure first check: SqlMetadataRepository::ListLinksPage parameter binding
// (storage/sql) and RepositoryLinkLister::list.

using namespace url_shortener;

namespace
{

// A unique SQLite file per run so parallel ctest processes never collide.
std::string unique_sqlite_path()
{
    static std::atomic<unsigned long long> counter {0};
    const auto n = counter.fetch_add(1);
    std::random_device rd;
    const auto nanos =
        std::chrono::steady_clock::now().time_since_epoch().count();
    auto path = std::filesystem::temp_directory_path()
        / ("url_shortener_admin_sqli_" + std::to_string(nanos) + "_"
           + std::to_string(rd()) + "_" + std::to_string(n) + ".sqlite3");
    std::filesystem::remove(path);
    return path.string();
}

std::shared_ptr<::IMetadataRepository> make_sqlite_repo()
{
    SqlConnectionConfig config;
    config.backend = SqlBackendKind::sqlite;
    config.dsn = unique_sqlite_path();
    return std::make_shared<SqlMetadataRepository>(
        std::make_shared<SqliteSessionFactory>(config),
        std::make_shared<SqliteSqlDialect>(),
        std::make_shared<SqlMetadataRowMapper>());
}

// Owns the lister wiring (store/service/cache) so they outlive the lister.
struct ListerFixture
{
    std::shared_ptr<::IMetadataRepository> repo;
    std::shared_ptr<ManualClock> clock;
    std::shared_ptr<app::ExpiringLinkCache> l1;
    std::shared_ptr<app::RepositoryLinkStore> store;
    test_fakes::FakeLinkStatsReader stats_reader;
    ServerConfig config;
    std::unique_ptr<app::LinkCommandService> service;
    std::unique_ptr<app::RepositoryLinkLister> lister;

    explicit ListerFixture(std::shared_ptr<::IMetadataRepository> repository)
        : repo(std::move(repository))
        , clock(std::make_shared<ManualClock>(
              std::chrono::system_clock::time_point {}))
        , l1(std::make_shared<app::ExpiringLinkCache>(*clock,
                                                      std::chrono::seconds(0)))
        , store(std::make_shared<app::RepositoryLinkStore>(repo, nullptr, l1,
                                                           *clock))
        , config(test_fakes::makeTestConfig())
    {
        service =
            std::make_unique<app::LinkCommandService>(*store, stats_reader,
                                                      config);
        lister = std::make_unique<app::RepositoryLinkLister>(repo, *service);
    }
};

// Seeds a few ordinary links with a shared, distinctive substring.
void seed(::IMetadataRepository& repo, const ManualClock& clock)
{
    for (int i = 0; i < 4; ++i) {
        ::CreateLinkRequest request;
        request.short_code = "sqli-seed-" + std::to_string(i);
        request.target_url = "https://example.com/" + std::to_string(i);
        ::RepoError err = ::RepoError::none;
        BOOST_REQUIRE_MESSAGE(
            repo.CreateLink(request, "id-" + std::to_string(i), clock.now(),
                            &err),
            "seed create " << i);
    }
}

const std::vector<std::string>& payloads()
{
    static const std::vector<std::string> p = {
        "' OR '1'='1",
        "'; DROP TABLE links;--",
        "\" OR \"1\"=\"1",
        "1; DELETE FROM links WHERE '1'='1",
        "%",     // SQL LIKE wildcard must not act as one here
        "_",     // SQL LIKE single-char wildcard
        "x' UNION SELECT * FROM app_users--"};
    return p;
}

// Runs the full injection matrix against one backend and asserts the table
// survives every payload.
void run_backend(const std::string& label,
                 std::shared_ptr<::IMetadataRepository> repo)
{
    ListerFixture fx(std::move(repo));
    seed(*fx.repo, *fx.clock);

    for (const std::string& payload : payloads()) {
        BOOST_TEST_CONTEXT(label << " / q=[" << payload << "]")
        {
            app::LinkListQuery q;
            q.status = app::list_status::all;
            q.q = payload;
            const auto res = fx.lister->list(q);
            BOOST_REQUIRE(res.ok());
            // A non-matching metacharacter payload yields zero rows - never the
            // whole table (which a `OR 1=1` injection would).
            BOOST_TEST(res.value->total == 0U);
        }
        BOOST_TEST_CONTEXT(label << " / tag=[" << payload << "]")
        {
            app::LinkListQuery q;
            q.status = app::list_status::all;
            q.tag = payload;
            const auto res = fx.lister->list(q);
            BOOST_REQUIRE(res.ok());
            BOOST_TEST(res.value->total == 0U);
        }
        BOOST_TEST_CONTEXT(label << " / campaign=[" << payload << "]")
        {
            app::LinkListQuery q;
            q.status = app::list_status::all;
            q.campaign = payload;
            const auto res = fx.lister->list(q);
            BOOST_REQUIRE(res.ok());
            BOOST_TEST(res.value->total == 0U);
        }
    }

    // The `links` table is intact after the whole payload matrix: all four seed
    // rows are still present and still queryable.
    app::LinkListQuery all;
    all.status = app::list_status::all;
    const auto final_list = fx.lister->list(all);
    BOOST_REQUIRE(final_list.ok());
    BOOST_TEST(final_list.value->total == 4U, label << " seed rows survive");
    for (int i = 0; i < 4; ++i) {
        BOOST_TEST(fx.repo->Exists("sqli-seed-" + std::to_string(i)),
                   label << " slug " << i << " survives");
    }

    // A legitimate substring filter still works (the payloads did not break
    // ordinary querying).
    app::LinkListQuery normal;
    normal.status = app::list_status::all;
    normal.q = "sqli-seed-";
    const auto normal_res = fx.lister->list(normal);
    BOOST_REQUIRE(normal_res.ok());
    BOOST_TEST(normal_res.value->total == 4U, label << " normal q matches");
}

}  // namespace

BOOST_AUTO_TEST_CASE(no_sql_injection_through_filters_inmemory)
{
    run_backend("inmemory", std::make_shared<::InMemoryMetadataRepository>());
}

BOOST_AUTO_TEST_CASE(no_sql_injection_through_filters_sqlite)
{
    run_backend("sqlite", make_sqlite_repo());
}
