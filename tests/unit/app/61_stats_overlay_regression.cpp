/**
 * @file 61_stats_overlay_regression.cpp
 * @brief Regression tests for the write-behind redirect-stat overlay
 * (milestone 0002 Task 04.0 defect-fix round, defects 1 and 2).
 *
 * Type: unit (app).
 * Scenario: a `RepositoryLinkStore` in write-behind mode accumulates a pending
 * redirect delta (merge-on-load). Every read-modify-write command on
 * `LinkCommandService` (update / enable / disable / delete / restore / replace
 * target) loads the overlay-merged view and writes it back; a correct store
 * must NOT persist that overlay (which, with the pending delta still present,
 * would double-count on the next read — defect 1), and the browse lister must
 * surface the same overlay the single-link read shows (defect 2).
 * Boundaries: N redirects not yet flushed; each mutation path; list vs. get.
 * On failure first check: RepositoryLinkStore::update stats-preservation
 * (GetById + set_stats_attribute), the store's page-read/flush synchronization,
 * and RepositoryLinkLister calling LinkCommandService::ReadPageWithLiveStats.
 */
#define BOOST_TEST_MODULE StatsOverlayRegression
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <url_shortener/app/expiring_link_cache.hpp>
#include <url_shortener/app/link_command_service.hpp>
#include <url_shortener/app/link_record_codec.hpp>
#include <url_shortener/app/repository_link_lister.hpp>
#include <url_shortener/app/repository_link_store.hpp>
#include <url_shortener/core/clock.hpp>
#include <url_shortener/core/types.hpp>
#include <url_shortener/storage/i_metadata_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_metadata_repository.hpp>

#include "app_test_fakes.hpp"
#include "repository_link_store_fakes.hpp"

using namespace url_shortener;

namespace
{

/// Owns a write-behind RepositoryLinkStore + service + lister over one shared
/// in-memory repository. The store flushes on a 30 s interval but no flusher
/// thread is started, so a pending delta stays pending for the whole test.
struct Fixture
{
    std::shared_ptr<::IMetadataRepository> repo =
        std::make_shared<::InMemoryMetadataRepository>();
    std::shared_ptr<ManualClock> clock =
        std::make_shared<ManualClock>(std::chrono::system_clock::time_point {});
    std::shared_ptr<app::ExpiringLinkCache> l1 =
        std::make_shared<app::ExpiringLinkCache>(*clock,
                                                 std::chrono::seconds(0));
    std::shared_ptr<app::RepositoryLinkStore> store =
        std::make_shared<app::RepositoryLinkStore>(repo, nullptr, l1, *clock);
    test_fakes::FakeLinkStatsReader stats_reader;
    ServerConfig config = test_fakes::makeTestConfig();
    app::LinkCommandService service {*store, stats_reader, config};
    app::RepositoryLinkLister lister {repo, service};

    /// Creates a link and records @p n unflushed redirects for it.
    void seed(const std::string& slug, int n)
    {
        app::CreateLinkCommand create;
        create.target_url = "https://example.com/" + slug;
        create.slug = slug;
        const auto created = service.CreateLink(create);
        BOOST_REQUIRE_MESSAGE(created.ok(), created.error.detail);

        const auto link = store->findBySlug(slug);
        BOOST_REQUIRE(link.has_value());
        for (int i = 0; i < n; ++i) {
            BOOST_CHECK(store->recordRedirect(*link));
        }
    }

    /// The live total_redirects `link.get` reports for @p slug.
    std::uint64_t getTotal(const std::string& slug)
    {
        app::GetLinkQuery q;
        q.value = slug;
        const auto got = service.GetLink(q);
        BOOST_REQUIRE(got.ok() && got.value.has_value());
        return got.value->stats.total_redirects;
    }
};

}  // namespace

/**
 * [Unit][App] An update never changes the stored statistics: after three
 * unflushed redirects, repeated PATCH/update leaves the live total at 3, never
 * 6/9/12 (defect 1).
 */
BOOST_AUTO_TEST_CASE(update_does_not_inflate_stored_stats)
{
    Fixture f;
    f.seed("upd-a", 3);
    BOOST_CHECK_EQUAL(f.getTotal("upd-a"), 3u);

    for (int round = 0; round < 3; ++round) {
        app::UpdateLinkCommand cmd;
        cmd.slug = "upd-a";
        cmd.tags = std::vector<std::string> {"x", "y"};
        const auto res = f.service.UpdateLink(cmd);
        BOOST_REQUIRE_MESSAGE(res.ok(), res.error.detail);
        // The returned view carries the live (merged) stats, still 3.
        BOOST_CHECK_EQUAL(res.value->stats.total_redirects, 3u);
        // And the next read is still 3, never inflated.
        BOOST_CHECK_EQUAL(f.getTotal("upd-a"), 3u);
    }
}

/**
 * [Unit][App] enable/disable (SetLinkEnabled), delete and restore likewise
 * preserve the stored statistics (defect 1, every read-modify-write path).
 */
BOOST_AUTO_TEST_CASE(lifecycle_paths_do_not_inflate_stored_stats)
{
    Fixture f;

    f.seed("en-a", 3);
    app::SetLinkEnabledCommand dis;
    dis.slug = "en-a";
    dis.enabled = false;
    BOOST_REQUIRE(f.service.SetLinkEnabled(dis).ok());
    BOOST_CHECK_EQUAL(f.getTotal("en-a"), 3u);
    dis.enabled = true;
    BOOST_REQUIRE(f.service.SetLinkEnabled(dis).ok());
    BOOST_CHECK_EQUAL(f.getTotal("en-a"), 3u);

    f.seed("del-a", 3);
    app::DeleteLinkCommand del;
    del.slug = "del-a";
    BOOST_REQUIRE(f.service.DeleteLink(del).ok());
    BOOST_CHECK_EQUAL(f.getTotal("del-a"), 3u);
    app::RestoreLinkCommand rest;
    rest.slug = "del-a";
    BOOST_REQUIRE(f.service.RestoreLink(rest).ok());
    BOOST_CHECK_EQUAL(f.getTotal("del-a"), 3u);

    f.seed("rep-a", 3);
    app::ReplaceLinkTargetCommand rep;
    rep.slug = "rep-a";
    rep.target_url = "https://example.com/rep-a/new";
    BOOST_REQUIRE(f.service.ReplaceLinkTarget(rep).ok());
    BOOST_CHECK_EQUAL(f.getTotal("rep-a"), 3u);
}

/**
 * [Unit][App] The browse lister surfaces the same live overlay the single-link
 * read does: after three unflushed redirects, the list row's total and
 * last_accessed match `link.get` (defect 2).
 */
BOOST_AUTO_TEST_CASE(list_row_matches_get_for_live_stats)
{
    Fixture f;
    f.seed("lst-a", 3);

    app::GetLinkQuery gq;
    gq.value = "lst-a";
    const auto got = f.service.GetLink(gq);
    BOOST_REQUIRE(got.ok() && got.value.has_value());
    BOOST_CHECK_EQUAL(got.value->stats.total_redirects, 3u);

    app::LinkListQuery lq;  // default: active, newest first
    const auto listed = f.lister.list(lq);
    BOOST_REQUIRE(listed.ok() && listed.value.has_value());

    bool found = false;
    for (const app::LinkView& row : listed.value->items) {
        if (row.slug == "lst-a") {
            found = true;
            BOOST_CHECK_EQUAL(row.stats.total_redirects,
                              got.value->stats.total_redirects);
            BOOST_CHECK(row.stats.last_accessed_at
                        == got.value->stats.last_accessed_at);
            BOOST_CHECK(row.stats.last_accessed_at.has_value());
        }
    }
    BOOST_CHECK(found);
}

namespace
{

/// Owns a write-behind RepositoryLinkStore over a controllable fake repository,
/// so a test can force the in-`update()` GetById re-read to miss or error (F5).
/// No flusher thread is started, so a pending delta stays pending until an
/// explicit `flush_stats()`.
struct DirectFixture
{
    std::shared_ptr<FakeMetadataRepository> repo =
        std::make_shared<FakeMetadataRepository>();
    ManualClock clock {std::chrono::system_clock::time_point {}};
    std::shared_ptr<app::ExpiringLinkCache> l1 =
        std::make_shared<app::ExpiringLinkCache>(clock,
                                                 std::chrono::seconds(0));
    app::RepositoryLinkStore store {repo, nullptr, l1, clock};

    /// Creates a link through the store and returns its overlay-merged view
    /// after recording @p n unflushed redirects.
    url_shortener::Link seedWithRedirects(const std::string& slug, int n)
    {
        url_shortener::Link link = makeLink(slug);
        url_shortener::app::AppError err;
        BOOST_REQUIRE_MESSAGE(store.create(link, &err), err.detail);
        auto merged = store.findBySlug(slug);
        BOOST_REQUIRE(merged.has_value());
        for (int i = 0; i < n; ++i) {
            BOOST_REQUIRE(store.recordRedirect(*merged));
        }
        merged = store.findBySlug(slug);
        BOOST_REQUIRE(merged.has_value());
        return *merged;
    }
};

}  // namespace

/**
 * [Unit][App] A page snapshot cannot straddle the flusher's drain-and-persist
 * transition: the list read is held after its stale repository snapshot, then
 * a concurrent flush is forced to wait until the live overlay is applied.
 *
 * Scenario:
 *   Given one unflushed redirect and a page read paused after its repository
 *   snapshot.
 *   When the flusher runs concurrently and the page read resumes.
 *   Then the page reports the redirect exactly once before the flush completes.
 *
 * Boundaries: one link, one pending redirect, one concurrent explicit flush.
 *
 * If this breaks, first check the shared page-read/flush mutex and the pending
 * overlay applied by `ReadPageWithLiveStats`.
 */
BOOST_AUTO_TEST_CASE(list_read_and_live_overlay_are_atomic_with_flush)
{
    DirectFixture f;
    const url_shortener::Link link = makeLink("flushpg");
    url_shortener::app::AppError error;
    BOOST_REQUIRE(f.store.create(link, &error));
    const auto loaded = f.store.findBySlug(link.slug);
    BOOST_REQUIRE(loaded.has_value());
    BOOST_REQUIRE(f.store.recordRedirect(*loaded));

    test_fakes::FakeLinkStatsReader stats_reader;
    const ServerConfig config = test_fakes::makeTestConfig();
    app::LinkCommandService service {f.store, stats_reader, config};
    app::RepositoryLinkLister lister {f.repo, service};

    std::mutex gate_mutex;
    std::condition_variable gate_cv;
    bool page_copied = false;
    bool release_page = false;
    f.repo->after_list_snapshot = [&]
    {
        std::unique_lock<std::mutex> lock(gate_mutex);
        page_copied = true;
        gate_cv.notify_one();
        gate_cv.wait(lock, [&] { return release_page; });
    };

    std::optional<app::Result<app::LinkListPage>> listed;
    app::LinkListQuery query;
    std::thread list_thread([&] { listed = lister.list(query); });
    bool page_snapshot_ready = false;
    {
        std::unique_lock<std::mutex> lock(gate_mutex);
        page_snapshot_ready = gate_cv.wait_for(
            lock, std::chrono::seconds(2), [&] { return page_copied; });
    }
    if (!page_snapshot_ready) {
        {
            std::lock_guard<std::mutex> lock(gate_mutex);
            release_page = true;
        }
        gate_cv.notify_one();
        list_thread.join();
        BOOST_FAIL("list did not reach its repository snapshot barrier");
    }

    std::atomic<bool> flush_started {false};
    std::atomic<bool> flush_done {false};
    std::thread flush_thread(
        [&]
        {
            flush_started.store(true, std::memory_order_release);
            f.store.flush_stats();
            flush_done.store(true, std::memory_order_release);
        });
    while (!flush_started.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const bool flush_waited_for_page =
        !flush_done.load(std::memory_order_acquire);

    {
        std::lock_guard<std::mutex> lock(gate_mutex);
        release_page = true;
    }
    gate_cv.notify_one();
    list_thread.join();
    flush_thread.join();
    f.repo->after_list_snapshot = {};

    BOOST_TEST(flush_waited_for_page);
    BOOST_REQUIRE(listed.has_value());
    BOOST_REQUIRE(listed->ok() && listed->value.has_value());
    BOOST_REQUIRE_EQUAL(listed->value->items.size(), 1u);
    BOOST_CHECK_EQUAL(listed->value->items.front().stats.total_redirects, 1u);
}

/**
 * [Unit][App] F5(i): when the in-`update()` GetById re-read misses with NO
 * repository error (a concurrent delete), `update()` returns the store's
 * not_found WITHOUT calling UpdateLink, so the overlay-merged stats are never
 * persisted.
 */
BOOST_AUTO_TEST_CASE(update_skips_write_when_record_vanished_no_error)
{
    DirectFixture f;
    const url_shortener::Link merged = f.seedWithRedirects("van", 2);

    const int updates_before = f.repo->update_calls;
    f.repo->get_by_id_force_miss = true;  // concurrent delete race

    url_shortener::app::AppError err;
    const bool ok = f.store.update(merged, &err);

    BOOST_TEST(ok == false);
    BOOST_CHECK_EQUAL(err.code, url_shortener::app::AppErrorCode::not_found);
    // No write happened: the overlay was never persisted.
    BOOST_CHECK_EQUAL(f.repo->update_calls, updates_before);
}

/**
 * [Unit][App] F5(ii): when the in-`update()` GetById re-read reports a backend
 * error, `update()` returns the storage failure WITHOUT calling UpdateLink; and
 * after recovery + a flush the persisted total is exact (no lost and no
 * double-counted delta).
 */
BOOST_AUTO_TEST_CASE(update_reports_storage_failure_on_reread_error_then_exact)
{
    DirectFixture f;
    const url_shortener::Link merged = f.seedWithRedirects("err", 3);

    const int updates_before = f.repo->update_calls;
    f.repo->get_by_id_error = ::RepoError::transient_failure;

    url_shortener::app::AppError err;
    const bool ok = f.store.update(merged, &err);

    BOOST_TEST(ok == false);
    BOOST_CHECK_EQUAL(err.code,
                      url_shortener::app::AppErrorCode::storage_failure);
    BOOST_CHECK_EQUAL(f.repo->update_calls, updates_before);

    // Recover and flush the still-pending delta exactly once.
    f.repo->get_by_id_error = ::RepoError::none;
    f.store.flush_stats();

    const auto rec = f.repo->snapshot("err");
    BOOST_REQUIRE(rec.has_value());
    const auto stats = app::get_stats_attribute(rec->attributes);
    BOOST_REQUIRE(stats.has_value());
    // Exactly the 3 recorded redirects: not lost, not double-counted.
    BOOST_CHECK_EQUAL(stats->total_redirects, 3u);
}

/**
 * [Unit][App] F5: `mergeLiveStats` does not hold the stats mutex across the
 * whole page, so a redirect can be recorded concurrently with a large-page
 * merge without a delta being lost or double-applied. Two threads run for a
 * bounded number of iterations; the final persisted total equals the number of
 * redirects recorded by the writer thread.
 */
BOOST_AUTO_TEST_CASE(merge_live_stats_concurrent_with_record_redirect)
{
    DirectFixture f;

    // A large page of views, plus the one slug the writer thread hammers.
    constexpr int k_page = 500;
    std::vector<app::LinkView> page;
    page.reserve(k_page);
    for (int i = 0; i < k_page; ++i) {
        char slug[16];
        std::snprintf(slug, sizeof(slug), "pg%04d", i);
        app::LinkView v;
        v.slug = slug;
        page.push_back(v);
    }

    url_shortener::Link hot = makeLink("hotslug");
    url_shortener::app::AppError err;
    BOOST_REQUIRE_MESSAGE(f.store.create(hot, &err), err.detail);
    const auto hot_view = f.store.findBySlug("hotslug");
    BOOST_REQUIRE(hot_view.has_value());

    constexpr std::uint64_t k_records = 5000;
    std::atomic<bool> writer_done {false};

    // Merger thread: repeatedly merge the large page while the writer records.
    std::thread merger(
        [&]
        {
            while (!writer_done.load(std::memory_order_relaxed)) {
                std::vector<app::LinkView> copy = page;
                f.store.mergeLiveStats(copy);
            }
            // One final merge after the writer finished.
            std::vector<app::LinkView> copy = page;
            f.store.mergeLiveStats(copy);
        });

    for (std::uint64_t i = 0; i < k_records; ++i) {
        BOOST_REQUIRE(f.store.recordRedirect(*hot_view));
    }
    writer_done.store(true, std::memory_order_relaxed);
    merger.join();

    // Flush and assert the persisted total is exactly the recorded count: the
    // concurrent merges neither lost nor double-applied any delta.
    f.store.flush_stats();
    const auto rec = f.repo->snapshot("hotslug");
    BOOST_REQUIRE(rec.has_value());
    const auto stats = app::get_stats_attribute(rec->attributes);
    BOOST_REQUIRE(stats.has_value());
    BOOST_CHECK_EQUAL(stats->total_redirects, k_records);
}
