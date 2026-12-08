#define BOOST_TEST_MODULE admin_secret_arg_test
#include <memory>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/commands/user_commands.hpp"
#include "url_shortener/commands/audit.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/security/user_management_service.hpp"

// Test type: unit (T-188 secret-argument gag across every command-layer sink).
// Scenario: a distinctive password value handed to user.create /
// user.reset_password never appears in the response body, the error envelope,
// any captured audit record (all fields: principal/transport/command/target/
// outcome/fields), across success, validation-failure, denial and conflict
// outcomes. The audit `fields` carry only argument NAMES (`password`, `role`),
// never the value, and the audit target is the opaque id, not the username
// (T-203).
// Boundaries: success vs invalid_field vs not_authorized vs slug_conflict.
// On failure first check: ArgSpec::secret + ArgsView scrubbing (arg_spec.cpp),
// command_registry.cpp audit_field_names, user_commands.cpp handlers.

using namespace url_shortener;
using commands::AuditRecord;
using commands::CommandRegistry;
using commands::CommandRequest;
using commands::CommandResponse;

namespace
{

/// A distinctive synthetic password built at RUNTIME from fragments (never a
/// committed literal), so the test can grep for it in every sink without
/// tripping the repo secret-scan.
std::string distinctivePassword()
{
    return std::string("SEKRET") + "_pw_" + "9x7q" + "_distinct";
}

/// Captures every AuditRecord the registry emits.
class RecordingAuditSink final : public commands::IAuditSink
{
public:
    void record(const AuditRecord& record) noexcept override
    {
        records.push_back(record);
    }
    std::vector<AuditRecord> records;
};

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
    CommandRegistry registry;
    std::shared_ptr<RecordingAuditSink> sink =
        std::make_shared<RecordingAuditSink>();

    Fixture()
    {
        createSchema(db);
        registry.add(admin::makeUserCreateDescriptor(svc));
        registry.add(admin::makeUserResetPasswordDescriptor(svc));
        registry.set_audit_sink(sink);
    }

    commands::CallerContext caller(ControlSet role) const
    {
        commands::CallerContext c;
        c.principal = "rootadmin";
        c.control_set = role;
        c.transport = "admin";
        return c;
    }

    CommandResponse run(ControlSet role,
                        const std::string& command,
                        const std::string& args)
    {
        CommandRequest req;
        req.v = 1;
        req.id = "t-1";
        req.command = command;
        req.args_json = args;
        return registry.execute(caller(role), req);
    }

    void assertSecretAbsentFromRecords() const
    {
        const std::string secret = distinctivePassword();
        for (const AuditRecord& r : sink->records) {
            BOOST_TEST(r.principal.find(secret) == std::string::npos);
            BOOST_TEST(r.transport.find(secret) == std::string::npos);
            BOOST_TEST(r.command.find(secret) == std::string::npos);
            BOOST_TEST(r.target.find(secret) == std::string::npos);
            BOOST_TEST(r.outcome.find(secret) == std::string::npos);
            for (const std::string& field : r.fields) {
                BOOST_TEST(field.find(secret) == std::string::npos);
            }
        }
    }
};

std::string createArgs(const std::string& username, const std::string& role)
{
    return "{\"username\":\"" + username + "\",\"password\":\""
        + distinctivePassword() + "\",\"role\":\"" + role + "\"}";
}

}  // namespace

BOOST_AUTO_TEST_CASE(secret_absent_on_success)
{
    Fixture f;
    const std::string secret = distinctivePassword();
    const CommandResponse r =
        f.run(ControlSet::Admin, "user.create", createArgs("viewer1", "admin"));
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.result_json.find(secret) == std::string::npos);
    f.assertSecretAbsentFromRecords();

    // Positive: the audit row names the NON-addressing fields (names, not
    // values) and targets the opaque id, not the username.
    BOOST_REQUIRE_EQUAL(f.sink->records.size(), 1U);
    const AuditRecord& row = f.sink->records.front();
    BOOST_TEST(row.command == "user.create");
    BOOST_TEST(row.target != "viewer1");  // opaque id, not the username
    BOOST_TEST(!row.target.empty());
    bool has_password_name = false;
    bool has_username_name = false;
    for (const std::string& field : row.fields) {
        if (field == "password") {
            has_password_name = true;
        }
        if (field == "username") {
            has_username_name = true;
        }
    }
    BOOST_TEST(has_password_name);  // the NAME is recorded (never the value)
    BOOST_TEST(!has_username_name);  // addressing arg excluded (T-203)
}

BOOST_AUTO_TEST_CASE(secret_absent_on_validation_failure)
{
    Fixture f;
    // Weak password: fails the handler's min-length policy.
    const CommandResponse r = f.run(
        ControlSet::Admin,
        "user.create",
        "{\"username\":\"viewer2\",\"password\":\"short\",\"role\":\"admin\"}");
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.message.find("short") == std::string::npos);
    f.assertSecretAbsentFromRecords();
}

BOOST_AUTO_TEST_CASE(secret_absent_on_denial)
{
    Fixture f;
    const std::string secret = distinctivePassword();
    // A non-admin caller is denied before the handler runs; the password still
    // travelled in args_json but must not surface in the denial envelope/audit.
    const CommandResponse r =
        f.run(ControlSet::User, "user.create", createArgs("viewer3", "admin"));
    BOOST_TEST(!r.ok);
    BOOST_CHECK(r.error.code == commands::CommandErrorCode::not_authorized);
    BOOST_TEST(r.error.message.find(secret) == std::string::npos);
    f.assertSecretAbsentFromRecords();
}

BOOST_AUTO_TEST_CASE(secret_absent_on_conflict)
{
    Fixture f;
    const std::string secret = distinctivePassword();
    BOOST_REQUIRE(
        f.run(ControlSet::Admin, "user.create", createArgs("dupe", "admin"))
            .ok);
    const CommandResponse r =
        f.run(ControlSet::Admin, "user.create", createArgs("dupe", "admin"));
    BOOST_TEST(!r.ok);
    BOOST_CHECK(r.error.code == commands::CommandErrorCode::slug_conflict);
    BOOST_TEST(r.error.message.find(secret) == std::string::npos);
    f.assertSecretAbsentFromRecords();
}

BOOST_AUTO_TEST_CASE(secret_absent_on_reset_password)
{
    Fixture f;
    const std::string secret = distinctivePassword();
    BOOST_REQUIRE(
        f.run(ControlSet::Admin, "user.create", createArgs("viewer1", "admin"))
            .ok);
    const CommandResponse r =
        f.run(ControlSet::Admin,
              "user.reset_password",
              "{\"username\":\"viewer1\",\"password\":\"" + secret + "\"}");
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.result_json.find(secret) == std::string::npos);
    f.assertSecretAbsentFromRecords();
}
