#define BOOST_TEST_MODULE admin_audit_repository_contract
#include <boost/test/unit_test.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include <soci/postgresql/soci-postgresql.h>
#include <soci/soci.h>

#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"
#include "url_shortener/storage/sql/sql_admin_audit_repository.hpp"

// Test type: contract (backend-agnostic repository suite, ADR 0004 §12).
// Scenario: IAdminAuditRepository append/query against every adapter
//   (in-memory + SQLite always; PostgreSQL when URL_SHORTENER_TEST_POSTGRES_DSN
//   is set), covering round-trip, filter correctness, paging, newest-first
//   ordering, and the control-byte-stripping / no-secret invariant.
// Boundaries: null out page, inverted paging, control bytes in stored fields.
// On failure first check: the filter predicate in sql_admin_audit_repository.cpp
//   and the sanitizeAuditRecord() stripping shared by both adapters.

using url_shortener::storage::AdminAuditPage;
using url_shortener::storage::AdminAuditQuery;
using url_shortener::storage::AdminAuditRecord;
using url_shortener::storage::IAdminAuditRepository;
using url_shortener::storage::inmemory::InMemoryAdminAuditRepository;
using url_shortener::storage::sql::SqlAdminAuditRepository;

namespace
{

/// A named repository factory; each call returns a fresh, empty repository so
/// every contract case starts from a known-empty trail.
struct Harness
{
    std::string name;
    std::function<std::shared_ptr<IAdminAuditRepository>()> make;
};

/// Per-process unique SQLite file for the contract trail (parallel ctest).
const std::string& sqlite_path()
{
    static const std::string path = []
    {
        std::random_device device;
        const auto draw = (static_cast<unsigned long long>(device()) << 32U)
            ^ static_cast<unsigned long long>(device());
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer),
                      "url_shortener_admin_audit_%llx.sqlite3", draw);
        return (std::filesystem::temp_directory_path() / buffer).string();
    }();
    return path;
}

/// Base Postgres DSN, or empty when the suite's Postgres leg is disabled.
std::string postgres_base_dsn()
{
    const char* dsn = std::getenv("URL_SHORTENER_TEST_POSTGRES_DSN");
    return dsn != nullptr ? std::string(dsn) : std::string();
}

std::vector<Harness> make_harnesses()
{
    std::vector<Harness> out;
    out.push_back({"inmemory",
                   []
                   { return std::make_shared<InMemoryAdminAuditRepository>(); }});
    out.push_back({"sqlite",
                   []
                   {
                       std::error_code ec;
                       for (const char* suffix : {"", "-wal", "-shm", "-journal"})
                       {
                           std::filesystem::remove(sqlite_path() + suffix, ec);
                       }
                       return std::make_shared<SqlAdminAuditRepository>(
                           sqlite_path());
                   }});
    if (const std::string base = postgres_base_dsn(); !base.empty()) {
        out.push_back({"postgres",
                       [base]
                       {
                           // Bootstrap the table, then clear it so each harness
                           // build starts from an empty shared trail.
                           auto repo =
                               std::make_shared<SqlAdminAuditRepository>(base);
                           soci::session session(soci::postgresql, base);
                           session << "DELETE FROM admin_audit_log";
                           return repo;
                       }});
    }
    return out;
}

AdminAuditRecord row(long long ts,
                     const std::string& user,
                     const std::string& action,
                     const std::string& result,
                     const std::string& target_id = std::string())
{
    AdminAuditRecord r;
    r.occurred_at = ts;
    r.console_user = user;
    r.transport = "admin";
    r.action = action;
    r.result = result;
    r.target_id = target_id;
    return r;
}

}  // namespace

BOOST_AUTO_TEST_CASE(append_then_query_roundtrip_newest_first)
{
    for (auto& h : make_harnesses()) {
        auto repo = h.make();
        std::string error;
        BOOST_TEST(repo->append(row(100, "alice", "user.create", "ok", "bob"),
                                &error),
                   h.name);
        BOOST_TEST(repo->append(row(200, "alice", "user.disable", "ok", "bob"),
                                &error),
                   h.name);
        BOOST_TEST(repo->append(row(150, "carol", "link.disable", "ok", "s1"),
                                &error),
                   h.name);

        AdminAuditQuery q;
        AdminAuditPage page;
        BOOST_REQUIRE_MESSAGE(repo->query(q, &page, &error), h.name);
        BOOST_TEST(page.total == 3U, h.name);
        BOOST_REQUIRE(page.items.size() == 3U);
        // Newest-first by occurred_at: 200, 150, 100.
        BOOST_TEST(page.items[0].occurred_at == 200, h.name);
        BOOST_TEST(page.items[1].occurred_at == 150, h.name);
        BOOST_TEST(page.items[2].occurred_at == 100, h.name);
        BOOST_TEST(page.items[0].action == "user.disable", h.name);
        BOOST_TEST(page.items[0].target_id == "bob", h.name);
    }
}

BOOST_AUTO_TEST_CASE(filters_are_anded_and_exact)
{
    for (auto& h : make_harnesses()) {
        auto repo = h.make();
        std::string error;
        repo->append(row(100, "alice", "user.create", "ok", "bob"), &error);
        repo->append(row(200, "alice", "user.disable", "not_authorized", "bob"),
                     &error);
        repo->append(row(150, "carol", "user.create", "ok", "dave"), &error);

        {
            AdminAuditQuery q;
            q.user = "alice";
            AdminAuditPage page;
            BOOST_REQUIRE(repo->query(q, &page, &error));
            BOOST_TEST(page.total == 2U, h.name);
        }
        {
            AdminAuditQuery q;
            q.action = "user.create";
            q.result = "ok";
            AdminAuditPage page;
            BOOST_REQUIRE(repo->query(q, &page, &error));
            BOOST_TEST(page.total == 2U, h.name);
        }
        {
            AdminAuditQuery q;
            q.user = "alice";
            q.result = "not_authorized";
            AdminAuditPage page;
            BOOST_REQUIRE(repo->query(q, &page, &error));
            BOOST_TEST(page.total == 1U, h.name);
            BOOST_REQUIRE(page.items.size() == 1U);
            BOOST_TEST(page.items[0].action == "user.disable", h.name);
        }
        {
            AdminAuditQuery q;
            q.from = 120;
            q.to = 180;
            AdminAuditPage page;
            BOOST_REQUIRE(repo->query(q, &page, &error));
            BOOST_TEST(page.total == 1U, h.name);
            BOOST_REQUIRE(page.items.size() == 1U);
            BOOST_TEST(page.items[0].console_user == "carol", h.name);
        }
        {
            AdminAuditQuery q;
            q.target_id = "dave";
            AdminAuditPage page;
            BOOST_REQUIRE(repo->query(q, &page, &error));
            BOOST_TEST(page.total == 1U, h.name);
        }
    }
}

BOOST_AUTO_TEST_CASE(paging_offset_and_limit)
{
    for (auto& h : make_harnesses()) {
        auto repo = h.make();
        std::string error;
        for (int i = 0; i < 5; ++i) {
            repo->append(row(100 + i, "alice", "user.create", "ok"), &error);
        }
        AdminAuditQuery q;
        q.limit = 2;
        q.offset = 1;
        AdminAuditPage page;
        BOOST_REQUIRE(repo->query(q, &page, &error));
        BOOST_TEST(page.total == 5U, h.name);
        BOOST_REQUIRE(page.items.size() == 2U);
        // Newest-first: 104,103,102,101,100 -> offset 1 => 103,102.
        BOOST_TEST(page.items[0].occurred_at == 103, h.name);
        BOOST_TEST(page.items[1].occurred_at == 102, h.name);
    }
}

BOOST_AUTO_TEST_CASE(control_bytes_are_stripped_from_stored_fields)
{
    for (auto& h : make_harnesses()) {
        auto repo = h.make();
        std::string error;
        AdminAuditRecord r = row(100, "al\nice", "user.\rcreate", "ok", "b\tob");
        r.metadata_json = std::string("{\"k\":\"v\x01\"}");
        BOOST_REQUIRE(repo->append(r, &error));

        AdminAuditQuery q;
        AdminAuditPage page;
        BOOST_REQUIRE(repo->query(q, &page, &error));
        BOOST_REQUIRE(page.items.size() == 1U);
        const auto& got = page.items[0];
        BOOST_TEST(got.console_user == "alice", h.name);
        BOOST_TEST(got.action == "user.create", h.name);
        BOOST_TEST(got.target_id == "bob", h.name);
        for (char c : got.console_user + got.action + got.target_id) {
            BOOST_TEST(static_cast<unsigned char>(c) >= 0x20, h.name);
        }
        if (got.metadata_json) {
            for (char c : *got.metadata_json) {
                BOOST_TEST(static_cast<unsigned char>(c) >= 0x20, h.name);
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(oversized_fields_are_capped_and_marked)
{
    for (auto& h : make_harnesses()) {
        auto repo = h.make();
        std::string error;
        AdminAuditRecord r =
            row(100, std::string(300, 'u'), "login.failure", "failure",
                std::string(300, 't'));
        BOOST_REQUIRE(repo->append(r, &error));

        AdminAuditQuery q;
        AdminAuditPage page;
        BOOST_REQUIRE(repo->query(q, &page, &error));
        BOOST_REQUIRE(page.items.size() == 1U);
        const auto& got = page.items[0];
        // Centrally capped at 128 bytes after stripping, with a truncation
        // marker (storage-DoS backstop, review #1).
        BOOST_TEST(got.console_user.size() == 128U, h.name);
        BOOST_TEST(got.target_id.size() == 128U, h.name);
        BOOST_TEST(got.console_user.substr(125) == "...", h.name);
    }
}

// Task 07.0 (Defect 2): rows sharing one occurred_at second come back in exact
// reverse insertion order (newest-first, insertion-order tie-break), and paging
// across that tie is stable - no dependence on the random opaque id.
BOOST_AUTO_TEST_CASE(same_second_rows_are_reverse_insertion_order_and_stable)
{
    for (auto& h : make_harnesses()) {
        auto repo = h.make();
        std::string error;
        // Five rows, same occurred_at, inserted t0..t4 in order.
        for (int i = 0; i < 5; ++i) {
            BOOST_REQUIRE(repo->append(
                row(500, "alice", "user.create", "ok", "t" + std::to_string(i)),
                &error));
        }

        AdminAuditQuery q;
        AdminAuditPage page;
        BOOST_REQUIRE(repo->query(q, &page, &error));
        BOOST_REQUIRE(page.items.size() == 5U);
        // Reverse insertion order: last appended (t4) is newest-first.
        BOOST_TEST(page.items[0].target_id == "t4", h.name);
        BOOST_TEST(page.items[1].target_id == "t3", h.name);
        BOOST_TEST(page.items[2].target_id == "t2", h.name);
        BOOST_TEST(page.items[3].target_id == "t1", h.name);
        BOOST_TEST(page.items[4].target_id == "t0", h.name);

        // Paging across the tie is stable: each disjoint window continues the
        // same total order with no duplicates or gaps.
        AdminAuditQuery p;
        p.limit = 2;
        p.offset = 0;
        AdminAuditPage page0;
        BOOST_REQUIRE(repo->query(p, &page0, &error));
        BOOST_REQUIRE(page0.items.size() == 2U);
        BOOST_TEST(page0.items[0].target_id == "t4", h.name);
        BOOST_TEST(page0.items[1].target_id == "t3", h.name);

        p.offset = 2;
        AdminAuditPage page1;
        BOOST_REQUIRE(repo->query(p, &page1, &error));
        BOOST_REQUIRE(page1.items.size() == 2U);
        BOOST_TEST(page1.items[0].target_id == "t2", h.name);
        BOOST_TEST(page1.items[1].target_id == "t1", h.name);

        p.offset = 4;
        AdminAuditPage page2;
        BOOST_REQUIRE(repo->query(p, &page2, &error));
        BOOST_REQUIRE(page2.items.size() == 1U);
        BOOST_TEST(page2.items[0].target_id == "t0", h.name);
    }
}

BOOST_AUTO_TEST_CASE(query_rejects_null_out)
{
    for (auto& h : make_harnesses()) {
        auto repo = h.make();
        std::string error;
        AdminAuditQuery q;
        BOOST_TEST(!repo->query(q, nullptr, &error), h.name);
        BOOST_TEST(!error.empty(), h.name);
    }
}

// Task 07.0 (T-194): deleteOlderThan removes strictly-older rows in bounded
// batches, reports the count, retains rows at or newer than the cutoff, and is
// a defensive no-op for max_rows == 0 (never a "delete all").
BOOST_AUTO_TEST_CASE(delete_older_than_is_bounded_time_only_and_counts)
{
    for (auto& h : make_harnesses()) {
        auto repo = h.make();
        std::string error;
        for (int i = 0; i < 6; ++i) {
            // occurred_at 100,110,...,150.
            repo->append(row(100 + i * 10, "alice", "user.create", "ok"),
                         &error);
        }

        // max_rows == 0 is a no-op (never "delete all").
        std::size_t deleted = 999;
        BOOST_REQUIRE(repo->deleteOlderThan(1000, 0, &deleted, &error));
        BOOST_TEST(deleted == 0U, h.name);
        {
            AdminAuditQuery q;
            AdminAuditPage page;
            BOOST_REQUIRE(repo->query(q, &page, &error));
            BOOST_TEST(page.total == 6U, h.name);
        }

        // Cutoff 130 (exclusive): rows 100,110,120 are strictly older (3), rows
        // 130,140,150 are retained. First bounded batch of 2 removes 2.
        deleted = 0;
        BOOST_REQUIRE(repo->deleteOlderThan(130, 2, &deleted, &error));
        BOOST_TEST(deleted == 2U, h.name);
        // Second batch removes the remaining 1 strictly-older row.
        deleted = 0;
        BOOST_REQUIRE(repo->deleteOlderThan(130, 2, &deleted, &error));
        BOOST_TEST(deleted == 1U, h.name);
        // Third batch removes nothing (the backlog is drained).
        deleted = 99;
        BOOST_REQUIRE(repo->deleteOlderThan(130, 2, &deleted, &error));
        BOOST_TEST(deleted == 0U, h.name);

        AdminAuditQuery q;
        AdminAuditPage page;
        BOOST_REQUIRE(repo->query(q, &page, &error));
        BOOST_TEST(page.total == 3U, h.name);
        BOOST_REQUIRE(page.items.size() == 3U);
        // The row exactly at the cutoff is retained (strictly-older only).
        BOOST_TEST(page.items[2].occurred_at == 130, h.name);
    }
}
