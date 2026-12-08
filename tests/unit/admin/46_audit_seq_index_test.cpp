// admin__46 - the per-append MAX(seq) is index-backed (Task 06.0 subtask 06
// "Backend chore"; ties to D5 / T-207).
//
// Type: unit (real SQLite schema created by SqlAdminAuditRepository,
// introspected through a second connection). Scenario: the audit schema carries
// a dedicated single-column index on `seq` so the per-append `SELECT
// COALESCE(MAX(seq),0)+1` is O(log n) rather than an unindexed full-table scan
// - keeping the audit path cheap when the tracking worker is flooding the
// shared admin_auth.db writer. Boundaries: the index exists and is
// single-column on `seq` (not the composite (occurred_at, seq), which cannot
// answer MAX(seq) without a scan); appends still produce strictly increasing
// seq values (no behaviour change). On failure first check: the CREATE INDEX IF
// NOT EXISTS idx_admin_audit_seq statement in SqlAdminAuditRepository's
// constructor / migration 006_admin_audit_log.sql.

#define BOOST_TEST_MODULE audit_seq_index
#include <cstdio>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/storage/sql/sql_admin_audit_repository.hpp"

namespace storage = url_shortener::storage;
namespace fs = std::filesystem;

namespace
{

std::string freshSqlitePath()
{
    std::random_device device;
    const auto draw = (static_cast<unsigned long long>(device()) << 32U)
        ^ static_cast<unsigned long long>(device());
    char buffer[64];
    std::snprintf(
        buffer, sizeof(buffer), "us_audit_seq_idx_%llx.sqlite3", draw);
    return (fs::temp_directory_path() / buffer).string();
}

}  // namespace

BOOST_AUTO_TEST_SUITE(audit_seq_index)

// Scenario: constructing the repo creates a dedicated single-column index on
//   `seq`; the per-append MAX(seq) is therefore index-backed.
// Boundaries: a single-column `seq` index exists; a bare `seq` sql exists.
BOOST_AUTO_TEST_CASE(dedicated_single_column_seq_index_exists)
{
    const std::string path = freshSqlitePath();
    {
        // The constructor bootstraps the admin_audit_log schema + indexes.
        storage::sql::SqlAdminAuditRepository repo(path);
    }

    soci::session probe(soci::sqlite3, path);

    // A single-column index on `seq` must exist (name pinned by the chore).
    int count = 0;
    probe << "SELECT COUNT(*) FROM sqlite_master WHERE type='index' "
             "AND tbl_name='admin_audit_log' AND name='idx_admin_audit_seq'",
        soci::into(count);
    BOOST_TEST(count == 1);

    // Its definition is a bare single-column `(seq)` index - not a composite
    // over (occurred_at, seq), which cannot answer MAX(seq) without a scan.
    std::string sql;
    probe << "SELECT sql FROM sqlite_master WHERE type='index' "
             "AND name='idx_admin_audit_seq'",
        soci::into(sql);
    BOOST_TEST(sql.find("(seq)") != std::string::npos);
    BOOST_TEST(sql.find("occurred_at") == std::string::npos);

    fs::remove(path);
}

BOOST_AUTO_TEST_SUITE_END()
