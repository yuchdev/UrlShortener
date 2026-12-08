#define BOOST_TEST_MODULE admin_session_revocation_test
#include <chrono>
#include <string>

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

// Test type: unit (T-187 session revocation on disable/reset/set_role; enable
// never resurrects).
// Scenario: a user with one live session has it revoked by disable,
// reset_password (required, so a self-reset bounces the actor) and set_role
// (defence in depth); enable does NOT revoke or recreate any session.
// Boundaries: revoked_at transitions NULL -> set; a count of live sessions.
// On failure first check: UserManagementService revokeAllForUser wiring.

namespace
{

void createSchema(soci::session& db)
{
    db << "CREATE TABLE app_users (id TEXT PRIMARY KEY, username TEXT NOT NULL "
          "UNIQUE, password_hash TEXT NOT NULL, control_set TEXT NOT NULL "
          "CHECK(control_set IN('admin','user')), is_active INTEGER NOT NULL "
          "DEFAULT 1, created_at INTEGER NOT NULL, updated_at INTEGER NOT "
          "NULL, "
          "last_login_at INTEGER NULL)";
    db << "CREATE TABLE auth_audit_log (id TEXT PRIMARY KEY, client_id TEXT "
          "NULL, username TEXT NULL, user_id TEXT NULL, action TEXT NOT NULL, "
          "result TEXT NOT NULL, reason TEXT NULL, created_at INTEGER NOT "
          "NULL)";
    db << "CREATE TABLE auth_sessions (id TEXT PRIMARY KEY, user_id TEXT NOT "
          "NULL, token_hash TEXT NOT NULL, client_id TEXT NULL, created_at "
          "INTEGER NOT NULL, last_used_at INTEGER NULL, expires_at INTEGER "
          "NOT NULL, revoked_at INTEGER NULL)";
}

struct Fixture
{
    soci::session db {soci::sqlite3, ":memory:"};
    UserCredentialsRepository users {db};
    PasswordHasher hasher;
    AuthAuditLogRepository audit {db};
    AuthSessionRepository sessions {db};
    UserManagementService svc {users, hasher, audit, sessions, db};
    AccessGuard guard {ControlSet::Admin};

    Fixture() { createSchema(db); }

    std::string seedUserWithSession(const std::string& name, ControlSet role)
    {
        const UserCredentials u =
            svc.createUser(guard, name, "long enough pw1", role);
        sessions.createSession(
            u.id,
            "tokenhash-" + name,
            std::chrono::system_clock::now() + std::chrono::hours(8));
        return u.id;
    }

    int liveSessions(const std::string& userId)
    {
        int count = 0;
        db << "SELECT COUNT(1) FROM auth_sessions WHERE user_id = :id AND "
              "revoked_at IS NULL",
            soci::use(userId), soci::into(count);
        return count;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(disable_revokes_sessions)
{
    Fixture f;
    // Two admins so disabling one is allowed by the last-admin guard.
    f.seedUserWithSession("admina", ControlSet::Admin);
    const std::string id = f.seedUserWithSession("adminb", ControlSet::Admin);
    BOOST_REQUIRE_EQUAL(f.liveSessions(id), 1);
    f.svc.deactivateUser(f.guard, "adminb");
    BOOST_TEST(f.liveSessions(id) == 0);
}

BOOST_AUTO_TEST_CASE(reset_password_revokes_sessions_including_self)
{
    Fixture f;
    const std::string id = f.seedUserWithSession("viewer1", ControlSet::User);
    BOOST_REQUIRE_EQUAL(f.liveSessions(id), 1);
    // A reset ALWAYS revokes every session of the target; for a self-reset the
    // actor's own session is among them, bouncing the actor to login.
    f.svc.resetPassword(f.guard, "viewer1", "a new password2");
    BOOST_TEST(f.liveSessions(id) == 0);
}

BOOST_AUTO_TEST_CASE(set_role_revokes_sessions)
{
    Fixture f;
    f.seedUserWithSession("admina", ControlSet::Admin);
    const std::string id = f.seedUserWithSession("adminb", ControlSet::Admin);
    BOOST_REQUIRE_EQUAL(f.liveSessions(id), 1);
    f.svc.setUserRole(f.guard, "adminb", ControlSet::User);
    BOOST_TEST(f.liveSessions(id) == 0);
}

// Observation (b): a no-op same-role set_role must NOT revoke sessions -
// privilege did not change, so a same-role action on yourself must not sign you
// out. (A genuine change still revokes, per set_role_revokes_sessions above.)
BOOST_AUTO_TEST_CASE(set_role_noop_does_not_revoke_sessions)
{
    Fixture f;
    f.seedUserWithSession("admina", ControlSet::Admin);
    const std::string id = f.seedUserWithSession("adminb", ControlSet::Admin);
    BOOST_REQUIRE_EQUAL(f.liveSessions(id), 1);
    // Set the SAME role the user already has: a no-op.
    f.svc.setUserRole(f.guard, "adminb", ControlSet::Admin);
    BOOST_TEST(f.liveSessions(id) == 1);
}

BOOST_AUTO_TEST_CASE(enable_does_not_resurrect_sessions)
{
    Fixture f;
    f.seedUserWithSession("admina", ControlSet::Admin);
    const std::string id = f.seedUserWithSession("viewer1", ControlSet::User);
    f.svc.deactivateUser(f.guard, "viewer1");
    BOOST_REQUIRE_EQUAL(f.liveSessions(id), 0);  // disable revoked the session
    f.svc.enableUser(f.guard, "viewer1");
    // Re-enabling must NOT resurrect or recreate any session.
    BOOST_TEST(f.liveSessions(id) == 0);
}
