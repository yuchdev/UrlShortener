#define BOOST_TEST_MODULE admin_auth_store_test
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/service/admin_auth_store.hpp"

#if !defined(_WIN32)
#    include <soci/soci.h>
#    include <soci/sqlite3/soci-sqlite3.h>
#    include <sys/stat.h>

#    include "url_shortener/storage/sql/sql_identity_schema.hpp"
#endif

// Test type: unit (admin auth store file hardening + migration drift, review
//   #3/#4/#5/#10).
// Scenario: a fresh store file/dir are 0600/0700; a pre-existing
//   group-readable file or a symlinked path is refused; a pre-existing schema
//   without migration metadata is refused.
// On failure first check: AdminAuthStore ctor pre-create/perms checks and
//   run_migrations drift detection in admin_auth_store.cpp.

using url_shortener::admin::AdminAuthStore;
using url_shortener::admin::AdminAuthStoreError;

namespace
{

std::string unique_dir()
{
    std::random_device device;
    const auto draw = (static_cast<unsigned long long>(device()) << 32U)
        ^ static_cast<unsigned long long>(device());
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "us_store_%llx", draw);
    return (std::filesystem::temp_directory_path() / buffer).string();
}

struct TempDir
{
    std::string path = unique_dir();
    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

#if !defined(_WIN32)
unsigned mode_bits(const std::string& path)
{
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) {
        return 0xFFFFU;
    }
    return static_cast<unsigned>(st.st_mode & 0777);
}
#endif

}  // namespace

#if !defined(_WIN32)

BOOST_AUTO_TEST_CASE(fresh_store_file_is_0600_and_dir_is_0700)
{
    TempDir dir;
    AdminAuthStore store(dir.path);
    BOOST_TEST(mode_bits(store.path()) == 0600U);
    BOOST_TEST(mode_bits(dir.path) == 0700U);

    // The versioned auth-tables migration (005-equivalent) was applied: the
    // schema_migrations row and a secondary index exist (review #10).
    int version = 0;
    store.session() << "SELECT MAX(version) FROM schema_migrations",
        soci::into(version);
    BOOST_TEST(version == 1);
    int idx = 0;
    store.session() << "SELECT COUNT(*) FROM sqlite_master WHERE type='index' "
                       "AND name='idx_app_users_control_set'",
        soci::into(idx);
    BOOST_TEST(idx == 1);
}

// Security close review (low): bootstrapping the identity/tracking schema into
// the admin auth store (exactly the main.cpp sequence) must not relax the auth
// DB file mode. The main file stays 0600 and the dir stays 0700 afterwards.
BOOST_AUTO_TEST_CASE(identity_schema_bootstrap_keeps_db_0600_dir_0700)
{
    TempDir dir;
    AdminAuthStore store(dir.path);
    url_shortener::storage::sql::SqlIdentitySchema::Bootstrap(
        store.session(), /*is_postgres=*/false);
    BOOST_TEST(mode_bits(store.path()) == 0600U);
    BOOST_TEST(mode_bits(dir.path) == 0700U);
}

BOOST_AUTO_TEST_CASE(preexisting_group_readable_db_is_refused)
{
    TempDir dir;
    std::error_code ec;
    std::filesystem::create_directories(dir.path, ec);
    const std::string db = dir.path + "/admin_auth.db";
    {
        std::ofstream(db) << "x";
    }
    ::chmod(db.c_str(), 0644);
    BOOST_CHECK_THROW(AdminAuthStore {dir.path}, AdminAuthStoreError);
}

BOOST_AUTO_TEST_CASE(symlinked_db_path_is_refused)
{
    TempDir dir;
    std::error_code ec;
    std::filesystem::create_directories(dir.path, ec);
    const std::string target = dir.path + "/real_target.db";
    {
        std::ofstream(target) << "x";
    }
    ::chmod(target.c_str(), 0600);
    const std::string link = dir.path + "/admin_auth.db";
    std::filesystem::create_symlink(target, link, ec);
    BOOST_REQUIRE(!ec);
    BOOST_CHECK_THROW(AdminAuthStore {dir.path}, AdminAuthStoreError);
}

BOOST_AUTO_TEST_CASE(drifted_schema_without_migration_row_is_refused)
{
    TempDir dir;
    std::error_code ec;
    std::filesystem::create_directories(dir.path, ec);
    const std::string db = dir.path + "/admin_auth.db";
    {
        soci::session s(soci::sqlite3, db);
        s << "CREATE TABLE app_users (id TEXT PRIMARY KEY)";
    }
    ::chmod(db.c_str(), 0600);  // pass the perms check, reach drift detection
    BOOST_CHECK_THROW(AdminAuthStore {dir.path}, AdminAuthStoreError);
}

#else

BOOST_AUTO_TEST_CASE(fresh_store_opens_on_windows)
{
    TempDir dir;
    AdminAuthStore store(dir.path);
    BOOST_TEST(!store.path().empty());
}

#endif

BOOST_AUTO_TEST_CASE(missing_data_dir_throws)
{
    BOOST_CHECK_THROW(AdminAuthStore {std::string()}, AdminAuthStoreError);
}
