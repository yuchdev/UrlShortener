#define BOOST_TEST_MODULE admin_audit_repository_concurrency
#include <boost/test/unit_test.hpp>

#include <atomic>
#include <cstddef>
#include <string>
#include <thread>
#include <vector>

#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/sql/sql_admin_audit_repository.hpp"

// Test type: unit (thread-safety of the SQL audit repository, Task 07.0 req 8).
// Scenario: one thread appends, one reads (audit.list's query), and one runs the
//   bounded retention delete, all concurrently against the single
//   SqlAdminAuditRepository connection. The repository serializes every public
//   method through its own mutex, so appends/reads/deletes on the one SQLite
//   writer connection never tear or race; the test asserts no exception escaped,
//   every read succeeded, and no row was lost or double-counted (a conservation
//   invariant), rather than a vacuous "it ran".
// Boundaries: concurrent writer + reader + deleter; final conservation check.
// On failure first check: the mutex scope in sql_admin_audit_repository.cpp's
//   append/query/deleteOlderThan.

using url_shortener::storage::AdminAuditPage;
using url_shortener::storage::AdminAuditQuery;
using url_shortener::storage::AdminAuditRecord;
using url_shortener::storage::sql::SqlAdminAuditRepository;

namespace
{

AdminAuditRecord row(long long ts)
{
    AdminAuditRecord r;
    r.occurred_at = ts;
    r.console_user = "admin";
    r.transport = "admin";
    r.action = "user.create";
    r.result = "ok";
    return r;
}

}  // namespace

BOOST_AUTO_TEST_CASE(concurrent_append_read_and_retention_are_safe)
{
    SqlAdminAuditRepository repo(":memory:");
    constexpr int kAppends = 300;

    std::atomic<bool> threw{false};
    std::atomic<std::size_t> deleted_total{0};
    std::atomic<int> successful_reads{0};
    std::atomic<bool> appends_done{false};

    // Appender: ts = 1..kAppends (so ~ the first third are below the delete
    // cutoff of 100).
    std::thread appender(
        [&]
        {
            try {
                for (int i = 1; i <= kAppends; ++i) {
                    std::string error;
                    repo.append(row(i), &error);
                }
            }
            catch (...) {
                threw = true;
            }
            appends_done = true;
        });

    // Reader: run audit.list's query repeatedly while writes/deletes happen.
    std::thread reader(
        [&]
        {
            try {
                for (int i = 0; i < 400; ++i) {
                    AdminAuditQuery q;
                    q.limit = 50;
                    AdminAuditPage page;
                    std::string error;
                    if (repo.query(q, &page, &error)) {
                        ++successful_reads;
                    }
                }
            }
            catch (...) {
                threw = true;
            }
        });

    // Deleter: bounded retention passes for rows strictly older than ts=100.
    std::thread deleter(
        [&]
        {
            try {
                while (true) {
                    std::size_t d = 0;
                    std::string error;
                    repo.deleteOlderThan(100, 5, &d, &error);
                    deleted_total += d;
                    if (appends_done && d == 0) {
                        break;
                    }
                }
            }
            catch (...) {
                threw = true;
            }
        });

    appender.join();
    reader.join();
    deleter.join();

    BOOST_TEST(!threw.load());
    BOOST_TEST(successful_reads.load() == 400);

    // Conservation: every appended row is either still present or was counted by
    // the retention deleter exactly once (no tear, no loss, no double count).
    AdminAuditQuery q;
    AdminAuditPage page;
    std::string error;
    BOOST_REQUIRE(repo.query(q, &page, &error));
    BOOST_TEST(page.total + deleted_total.load()
               == static_cast<std::size_t>(kAppends));
    // The deleter removed only strictly-older rows (ts 1..99), so at most 99.
    BOOST_TEST(deleted_total.load() <= 99U);
}
