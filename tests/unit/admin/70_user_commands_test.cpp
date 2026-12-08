#define BOOST_TEST_MODULE admin_user_commands_test
#include <string>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/commands/user_commands.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/security/access_guard.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/security/user_management_service.hpp"

// Test type: unit (registry-level behaviour of the Task 07.0 `user.*` commands
// over a real UserManagementService on an in-memory SQLite store).
// Scenario: create/list/disable/enable/reset_password/set_role happy paths and
// every negative outcome the frontend reconciles against: bad role, undeclared
// member (mass-assignment), weak/over-long password, bad username grammar,
// duplicate + disabled-username reuse (conflict), unknown user (not_found), and
// the last-admin lockout guard on disable and demote (T-186/T-191/T-196).
// Boundaries: role enum admin|read-only (no default); username
// ^[a-z0-9][a-z0-9._-]{2,63}$; password 12..1024 bytes; summary never carries a
// hash or the opaque id.
// On failure first check: src/admin/commands/user_commands.cpp handlers and
// src/security/user_management_service.cpp.

using namespace url_shortener;
using commands::CommandRegistry;
using commands::CommandRequest;
using commands::CommandResponse;

namespace
{

void createSchema(soci::session& db)
{
    db << "CREATE TABLE app_users ("
          "id TEXT PRIMARY KEY, username TEXT NOT NULL UNIQUE, password_hash "
          "TEXT NOT NULL, control_set TEXT NOT NULL CHECK(control_set "
          "IN('admin','user')), is_active INTEGER NOT NULL DEFAULT 1, "
          "created_at "
          "INTEGER NOT NULL, updated_at INTEGER NOT NULL, last_login_at "
          "INTEGER "
          "NULL)";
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
    CommandRegistry registry;

    Fixture()
    {
        createSchema(db);
        registry.add(admin::makeUserListDescriptor(svc));
        registry.add(admin::makeUserCreateDescriptor(svc));
        registry.add(admin::makeUserDisableDescriptor(svc));
        registry.add(admin::makeUserEnableDescriptor(svc));
        registry.add(admin::makeUserResetPasswordDescriptor(svc));
        registry.add(admin::makeUserSetRoleDescriptor(svc));
    }

    commands::CallerContext admin(const std::string& who = "rootadmin") const
    {
        commands::CallerContext c;
        c.principal = who;
        c.control_set = ControlSet::Admin;
        c.transport = "admin";
        return c;
    }

    CommandResponse run(const std::string& command, const std::string& args)
    {
        CommandRequest req;
        req.v = 1;
        req.id = "t-1";
        req.command = command;
        req.args_json = args;
        return registry.execute(admin(), req);
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(create_list_roundtrip_summary_shape)
{
    Fixture f;
    const CommandResponse created = f.run(
        "user.create",
        "{\"username\":\"viewer1\",\"password\":\"correct horse1\",\"role\":"
        "\"read-only\"}");
    BOOST_REQUIRE(created.ok);
    BOOST_TEST(created.result_json.find("\"username\":\"viewer1\"")
               != std::string::npos);
    BOOST_TEST(created.result_json.find("\"role\":\"read-only\"")
               != std::string::npos);
    BOOST_TEST(created.result_json.find("\"status\":\"active\"")
               != std::string::npos);
    BOOST_TEST(created.result_json.find("\"created_at\"") != std::string::npos);
    // Never a hash, the opaque id, or any credential material.
    BOOST_TEST(created.result_json.find("password") == std::string::npos);
    BOOST_TEST(created.result_json.find("hash") == std::string::npos);
    BOOST_TEST(created.result_json.find("\"id\"") == std::string::npos);

    BOOST_REQUIRE(
        f.run(
             "user.create",
             "{\"username\":\"admin2\",\"password\":\"another pass1\",\"role\":"
             "\"admin\"}")
            .ok);

    const CommandResponse listed = f.run("user.list", "{}");
    BOOST_REQUIRE(listed.ok);
    BOOST_TEST(listed.result_json.find("viewer1") != std::string::npos);
    BOOST_TEST(listed.result_json.find("admin2") != std::string::npos);
    BOOST_TEST(listed.result_json.find("\"total\":2") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(create_rejects_bad_role_and_unknown_member)
{
    Fixture f;
    const CommandResponse bad_role = f.run(
        "user.create",
        "{\"username\":\"viewer2\",\"password\":\"correct horse1\",\"role\":"
        "\"superadmin\"}");
    BOOST_TEST(!bad_role.ok);
    BOOST_CHECK(bad_role.error.code
                == commands::CommandErrorCode::invalid_field);

    // Mass-assignment (T-196): an undeclared member is rejected by the ArgSpec.
    const CommandResponse extra = f.run(
        "user.create",
        "{\"username\":\"viewer3\",\"password\":\"correct horse1\",\"role\":"
        "\"admin\",\"is_active\":false}");
    BOOST_TEST(!extra.ok);
    BOOST_CHECK(extra.error.code == commands::CommandErrorCode::invalid_field);
}

BOOST_AUTO_TEST_CASE(create_enforces_password_length)
{
    Fixture f;
    const CommandResponse too_short =
        f.run("user.create",
              "{\"username\":\"viewer4\",\"password\":\"short1\",\"role\":"
              "\"admin\"}");
    BOOST_TEST(!too_short.ok);
    BOOST_CHECK(too_short.error.code
                == commands::CommandErrorCode::invalid_field);
    // The value never appears in the error message (C6).
    BOOST_TEST(too_short.error.message.find("short1") == std::string::npos);

    const std::string long_pw(1025, 'a');
    const CommandResponse too_long =
        f.run("user.create",
              "{\"username\":\"viewer5\",\"password\":\"" + long_pw
                  + "\",\"role\":\"admin\"}");
    BOOST_TEST(!too_long.ok);
    BOOST_CHECK(too_long.error.code
                == commands::CommandErrorCode::invalid_field);
}

BOOST_AUTO_TEST_CASE(create_enforces_username_grammar)
{
    Fixture f;
    // Too short.
    BOOST_TEST(!f.run("user.create",
                      "{\"username\":\"ab\",\"password\":\"correct horse1\","
                      "\"role\":\"admin\"}")
                    .ok);
    // Reserved routing word.
    BOOST_TEST(!f.run("user.create",
                      "{\"username\":\"disable\",\"password\":\"correct "
                      "horse1\",\"role\":\"admin\"}")
                    .ok);
    // Leading punctuation.
    BOOST_TEST(!f.run("user.create",
                      "{\"username\":\"-bad\",\"password\":\"correct horse1\","
                      "\"role\":\"admin\"}")
                    .ok);
    // Upper-case folds to a valid lower-case username (by-body create folds).
    const CommandResponse folded = f.run(
        "user.create",
        "{\"username\":\"MixedCase\",\"password\":\"correct horse1\",\"role\":"
        "\"admin\"}");
    BOOST_REQUIRE(folded.ok);
    BOOST_TEST(folded.result_json.find("\"username\":\"mixedcase\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(duplicate_and_disabled_username_conflict)
{
    Fixture f;
    BOOST_REQUIRE(
        f.run("user.create",
              "{\"username\":\"dupe\",\"password\":\"correct horse1\",\"role\":"
              "\"read-only\"}")
            .ok);
    const CommandResponse dup =
        f.run("user.create",
              "{\"username\":\"dupe\",\"password\":\"correct horse1\",\"role\":"
              "\"read-only\"}");
    BOOST_TEST(!dup.ok);
    BOOST_CHECK(dup.error.code == commands::CommandErrorCode::slug_conflict);

    // Disable then attempt reuse: a disabled username is NOT reusable.
    BOOST_REQUIRE(f.run("user.disable", "{\"username\":\"dupe\"}").ok);
    const CommandResponse reuse =
        f.run("user.create",
              "{\"username\":\"dupe\",\"password\":\"correct horse1\",\"role\":"
              "\"read-only\"}");
    BOOST_TEST(!reuse.ok);
    BOOST_CHECK(reuse.error.code == commands::CommandErrorCode::slug_conflict);
}

BOOST_AUTO_TEST_CASE(unknown_user_is_not_found)
{
    Fixture f;
    BOOST_CHECK(f.run("user.disable", "{\"username\":\"ghost\"}").error.code
                == commands::CommandErrorCode::not_found);
    BOOST_CHECK(f.run("user.enable", "{\"username\":\"ghost\"}").error.code
                == commands::CommandErrorCode::not_found);
    BOOST_CHECK(
        f.run("user.set_role", "{\"username\":\"ghost\",\"role\":\"admin\"}")
            .error.code
        == commands::CommandErrorCode::not_found);
    BOOST_CHECK(
        f.run("user.reset_password",
              "{\"username\":\"ghost\",\"password\":\"correct horse1\"}")
            .error.code
        == commands::CommandErrorCode::not_found);
}

BOOST_AUTO_TEST_CASE(disable_then_enable_roundtrip)
{
    Fixture f;
    BOOST_REQUIRE(
        f.run("user.create",
              "{\"username\":\"viewer1\",\"password\":\"correct horse1\","
              "\"role\":\"read-only\"}")
            .ok);
    const CommandResponse disabled =
        f.run("user.disable", "{\"username\":\"viewer1\"}");
    BOOST_REQUIRE(disabled.ok);
    BOOST_TEST(disabled.result_json.find("\"status\":\"disabled\"")
               != std::string::npos);
    const CommandResponse enabled =
        f.run("user.enable", "{\"username\":\"viewer1\"}");
    BOOST_REQUIRE(enabled.ok);
    BOOST_TEST(enabled.result_json.find("\"status\":\"active\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(last_admin_cannot_be_disabled_or_demoted)
{
    Fixture f;
    // One admin + one read-only user.
    BOOST_REQUIRE(
        f.run("user.create",
              "{\"username\":\"onlyadmin\",\"password\":\"correct horse1\","
              "\"role\":\"admin\"}")
            .ok);
    BOOST_REQUIRE(
        f.run("user.create",
              "{\"username\":\"viewer1\",\"password\":\"correct horse1\","
              "\"role\":\"read-only\"}")
            .ok);

    const CommandResponse disable_last =
        f.run("user.disable", "{\"username\":\"onlyadmin\"}");
    BOOST_TEST(!disable_last.ok);
    BOOST_CHECK(disable_last.error.code
                == commands::CommandErrorCode::invalid_field);

    const CommandResponse demote_last = f.run(
        "user.set_role", "{\"username\":\"onlyadmin\",\"role\":\"read-only\"}");
    BOOST_TEST(!demote_last.ok);
    BOOST_CHECK(demote_last.error.code
                == commands::CommandErrorCode::invalid_field);

    // With a SECOND admin, demoting the first is allowed, and then the second
    // becomes the protected last admin.
    BOOST_REQUIRE(
        f.run("user.create",
              "{\"username\":\"admin2\",\"password\":\"correct horse1\","
              "\"role\":\"admin\"}")
            .ok);
    BOOST_REQUIRE(f.run("user.set_role",
                        "{\"username\":\"onlyadmin\",\"role\":\"read-only\"}")
                      .ok);
    BOOST_TEST(!f.run("user.disable", "{\"username\":\"admin2\"}").ok);
}

BOOST_AUTO_TEST_CASE(set_role_and_reset_password_happy)
{
    Fixture f;
    BOOST_REQUIRE(
        f.run("user.create",
              "{\"username\":\"viewer1\",\"password\":\"correct horse1\","
              "\"role\":\"read-only\"}")
            .ok);
    const CommandResponse promoted =
        f.run("user.set_role", "{\"username\":\"viewer1\",\"role\":\"admin\"}");
    BOOST_REQUIRE(promoted.ok);
    BOOST_TEST(promoted.result_json.find("\"role\":\"admin\"")
               != std::string::npos);

    const CommandResponse reset =
        f.run("user.reset_password",
              "{\"username\":\"viewer1\",\"password\":\"a new password2\"}");
    BOOST_REQUIRE(reset.ok);
    BOOST_TEST(reset.result_json.find("new password") == std::string::npos);
}
