#define BOOST_TEST_MODULE SecurityUserManagementServiceTest
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/security/access_guard.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/security/user_management_service.hpp"

static void createSchema(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS app_users ("
          "id TEXT PRIMARY KEY, username TEXT NOT NULL UNIQUE, password_hash "
          "TEXT NOT NULL,"
          "control_set TEXT NOT NULL CHECK(control_set IN('admin','user')),"
          "is_active INTEGER NOT NULL DEFAULT 1,"
          "created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, "
          "last_login_at INTEGER NULL"
          ")";
    db << "CREATE TABLE IF NOT EXISTS auth_audit_log ("
          "id TEXT PRIMARY KEY, client_id TEXT NULL, username TEXT NULL, "
          "user_id TEXT NULL,"
          "action TEXT NOT NULL, result TEXT NOT NULL, reason TEXT NULL, "
          "created_at INTEGER NOT NULL"
          ")";
    // The extended service revokes sessions on disable/reset/role-change
    // (Task 07.0, T-187), so the session table must exist.
    db << "CREATE TABLE IF NOT EXISTS auth_sessions ("
          "id TEXT PRIMARY KEY, user_id TEXT NOT NULL, token_hash TEXT NOT "
          "NULL,"
          "client_id TEXT NULL, created_at INTEGER NOT NULL, last_used_at "
          "INTEGER NOT NULL,"
          "expires_at INTEGER NOT NULL, revoked_at INTEGER NULL"
          ")";
}

BOOST_AUTO_TEST_CASE(admin_can_create_user)
{
    soci::session db(soci::sqlite3, ":memory:");
    createSchema(db);

    UserCredentialsRepository users(db);
    PasswordHasher hasher;
    AuthAuditLogRepository audit(db);
    AuthSessionRepository sessions(db);
    UserManagementService svc(users, hasher, audit, sessions, db);

    AccessGuard adminGuard(ControlSet::Admin);
    auto user = svc.createUser(adminGuard, "reader", "pass", ControlSet::User);
    BOOST_TEST(user.username == "reader");
    BOOST_CHECK(user.controlSet == ControlSet::User);
}

BOOST_AUTO_TEST_CASE(regular_user_cannot_create_user)
{
    soci::session db(soci::sqlite3, ":memory:");
    createSchema(db);

    UserCredentialsRepository users(db);
    PasswordHasher hasher;
    AuthAuditLogRepository audit(db);
    AuthSessionRepository sessions(db);
    UserManagementService svc(users, hasher, audit, sessions, db);

    AccessGuard userGuard(ControlSet::User);
    BOOST_CHECK_THROW(
        svc.createUser(userGuard, "reader", "pass", ControlSet::User),
        AccessDeniedError);
}

BOOST_AUTO_TEST_CASE(admin_can_list_users)
{
    soci::session db(soci::sqlite3, ":memory:");
    createSchema(db);

    UserCredentialsRepository users(db);
    PasswordHasher hasher;
    AuthAuditLogRepository audit(db);
    AuthSessionRepository sessions(db);
    UserManagementService svc(users, hasher, audit, sessions, db);

    AccessGuard adminGuard(ControlSet::Admin);
    svc.createUser(adminGuard, "alice", "pass", ControlSet::User);
    svc.createUser(adminGuard, "bob", "pass", ControlSet::Admin);

    auto list = svc.listUsers(adminGuard);
    BOOST_TEST(list.size() == 2U);
}

BOOST_AUTO_TEST_CASE(enable_on_active_user_is_idempotent)
{
    soci::session db(soci::sqlite3, ":memory:");
    createSchema(db);

    UserCredentialsRepository users(db);
    PasswordHasher hasher;
    AuthAuditLogRepository audit(db);
    AuthSessionRepository sessions(db);
    UserManagementService svc(users, hasher, audit, sessions, db);

    AccessGuard adminGuard(ControlSet::Admin);
    svc.createUser(adminGuard, "alice", "pass", ControlSet::Admin);

    // enableUser on an ALREADY-active user is a benign no-op: it returns the
    // (still active) user rather than erroring, and leaves the row active.
    const auto user = svc.enableUser(adminGuard, "alice");
    BOOST_TEST(user.username == "alice");
    BOOST_TEST(user.isActive);

    const auto found = users.findByUsername("alice");
    BOOST_REQUIRE(found.has_value());
    BOOST_TEST(found->isActive);
}

BOOST_AUTO_TEST_CASE(admin_can_deactivate_user)
{
    soci::session db(soci::sqlite3, ":memory:");
    createSchema(db);

    UserCredentialsRepository users(db);
    PasswordHasher hasher;
    AuthAuditLogRepository audit(db);
    AuthSessionRepository sessions(db);
    UserManagementService svc(users, hasher, audit, sessions, db);

    AccessGuard adminGuard(ControlSet::Admin);
    svc.createUser(adminGuard, "alice", "pass", ControlSet::User);
    svc.deactivateUser(adminGuard, "alice");

    // findByUsername returns nullopt for inactive users
    auto found = users.findByUsername("alice");
    BOOST_TEST(!found.has_value());
}
