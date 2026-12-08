#define BOOST_TEST_MODULE admin_last_admin_concurrency_test
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/security/access_guard.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/security/user_management_service.hpp"

// Test type: unit/concurrency (T-186 last-active-Admin lockout atomicity).
// Scenario: two threads, each over its own SQLite connection to a shared file,
// concurrently demote the two remaining active Admins. The count-and-mutate
// runs inside one BEGIN IMMEDIATE transaction, so the two transactions
// serialize: exactly one demotion succeeds and the console is never driven to
// zero active Admins.
// Boundaries: two Admins -> each thread excludes a DIFFERENT target from the
// "other active admin" count, so without atomicity both would pass.
// On failure first check: UserManagementService::setUserRole BEGIN IMMEDIATE +
// countOtherActiveAdmins.

namespace
{

void createSchema(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS app_users (id TEXT PRIMARY KEY, username "
          "TEXT NOT NULL UNIQUE, password_hash TEXT NOT NULL, control_set TEXT "
          "NOT NULL CHECK(control_set IN('admin','user')), is_active INTEGER "
          "NOT "
          "NULL DEFAULT 1, created_at INTEGER NOT NULL, updated_at INTEGER NOT "
          "NULL, last_login_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_audit_log (id TEXT PRIMARY KEY, "
          "client_id TEXT NULL, username TEXT NULL, user_id TEXT NULL, action "
          "TEXT NOT NULL, result TEXT NOT NULL, reason TEXT NULL, created_at "
          "INTEGER NOT NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_sessions (id TEXT PRIMARY KEY, "
          "user_id TEXT NOT NULL, token_hash TEXT NOT NULL, client_id TEXT "
          "NULL, "
          "created_at INTEGER NOT NULL, last_used_at INTEGER NULL, "
          "expires_at INTEGER NOT NULL, revoked_at INTEGER NULL)";
}

int countActiveAdmins(const std::string& path)
{
    soci::session db(soci::sqlite3, path);
    int count = 0;
    db << "SELECT COUNT(1) FROM app_users WHERE control_set = 'admin' AND "
          "is_active = 1",
        soci::into(count);
    return count;
}

}  // namespace

BOOST_AUTO_TEST_CASE(two_concurrent_demotions_leave_exactly_one_admin)
{
    const std::string path =
        "/tmp/urlsh_last_admin_" + std::to_string(::getpid()) + ".sqlite";
    std::remove(path.c_str());

    // Seed two active Admins on a dedicated connection.
    {
        soci::session seed(soci::sqlite3, path);
        createSchema(seed);
        UserCredentialsRepository users(seed);
        PasswordHasher hasher;
        AuthAuditLogRepository audit(seed);
        AuthSessionRepository sessions(seed);
        UserManagementService svc(users, hasher, audit, sessions, seed);
        AccessGuard guard(ControlSet::Admin);
        svc.createUser(guard, "admina", "long enough pw1", ControlSet::Admin);
        svc.createUser(guard, "adminb", "long enough pw1", ControlSet::Admin);
    }

    std::atomic<int> successes {0};
    const auto demote = [&](const std::string& target)
    {
        // Each thread gets its OWN connection (SQLite sessions are not shared
        // across threads) and waits on the write lock rather than erroring.
        soci::session db(soci::sqlite3, path);
        db << "PRAGMA busy_timeout = 5000";
        UserCredentialsRepository users(db);
        PasswordHasher hasher;
        AuthAuditLogRepository audit(db);
        AuthSessionRepository sessions(db);
        UserManagementService svc(users, hasher, audit, sessions, db);
        AccessGuard guard(ControlSet::Admin);
        try {
            svc.setUserRole(guard, target, ControlSet::User);
            successes.fetch_add(1);
        } catch (...) {
            // last_admin refusal or a transient busy: not a success.
        }
    };

    std::thread t1(demote, "admina");
    std::thread t2(demote, "adminb");
    t1.join();
    t2.join();

    // Exactly one demotion succeeded; the console still has one active Admin.
    BOOST_TEST(successes.load() == 1);
    BOOST_TEST(countActiveAdmins(path) == 1);

    std::remove(path.c_str());
}
