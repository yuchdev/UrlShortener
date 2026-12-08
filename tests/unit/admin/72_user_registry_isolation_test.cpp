#define BOOST_TEST_MODULE admin_user_registry_isolation_test
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/admin/commands/user_commands.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/audit.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/http/command_bridge.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/security/user_management_service.hpp"

// Test type: unit (T-190/T-201 registry isolation + T-188 job/async guard).
// Scenario: `user.*` are registered ONLY when the admin runtime bundle carries
// a user-management service; otherwise the registry answers unknown_command
// (the cmd/stdio/tui/public runtimes). The public REST bridge refuses any
// manage_users descriptor even for a loopback Admin. A read-only admin session
// gets not_authorized with no side effect and exactly one audit row. A secret
// argument on a job descriptor is rejected at registration (T-188 guard rail).
// Authorization never consults CallerContext.transport.
// On failure first check: admin_command_registration.cpp (user.* gating),
// command_registry.cpp (add guard + permission_check), command_bridge.cpp.

using namespace url_shortener;
using commands::CommandRegistry;
using commands::CommandRequest;
using commands::CommandResponse;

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

class RecordingAuditSink final : public commands::IAuditSink
{
public:
    void record(const commands::AuditRecord& record) noexcept override
    {
        records.push_back(record);
    }
    std::vector<commands::AuditRecord> records;
};

struct Store
{
    soci::session db {soci::sqlite3, ":memory:"};
    UserCredentialsRepository users {db};
    PasswordHasher hasher;
    AuthAuditLogRepository audit {db};
    AuthSessionRepository sessions {db};
    UserManagementService svc {users, hasher, audit, sessions, db};
    Store() { createSchema(db); }
};

}  // namespace

BOOST_AUTO_TEST_CASE(user_commands_absent_without_admin_service)
{
    // A runtime with no user-management service (the public/cmd/stdio/tui
    // shape) never registers `user.*`.
    CommandRegistry registry;
    admin::AdminRuntimeServices services;  // user_management == nullptr
    admin::registerAdminCommands(registry, services, nullptr);

    BOOST_TEST(registry.find("user.list") == nullptr);
    BOOST_TEST(registry.find("user.create") == nullptr);
    BOOST_TEST(registry.find("user.disable") == nullptr);
    BOOST_TEST(registry.find("user.enable") == nullptr);
    BOOST_TEST(registry.find("user.reset_password") == nullptr);
    BOOST_TEST(registry.find("user.set_role") == nullptr);

    // Executing an absent command answers unknown_command.
    CommandRequest req;
    req.v = 1;
    req.id = "t-1";
    req.command = "user.create";
    req.args_json = "{}";
    commands::CallerContext caller;
    caller.control_set = ControlSet::Admin;  // even a local Admin operator
    const CommandResponse r = registry.execute(caller, req);
    BOOST_TEST(!r.ok);
    BOOST_CHECK(r.error.code == commands::CommandErrorCode::unknown_command);
}

BOOST_AUTO_TEST_CASE(user_commands_present_with_admin_service)
{
    Store store;
    CommandRegistry registry;
    admin::AdminRuntimeServices services;
    services.user_management = &store.svc;
    admin::registerAdminCommands(registry, services, nullptr);

    BOOST_TEST(registry.find("user.list") != nullptr);
    BOOST_TEST(registry.find("user.create") != nullptr);
    BOOST_TEST(registry.find("user.set_role") != nullptr);
}

BOOST_AUTO_TEST_CASE(public_rest_bridge_refuses_manage_users_even_for_admin)
{
    Store store;
    CommandRegistry registry;
    registry.add(admin::makeUserCreateDescriptor(store.svc));

    // The public command bridge refuses any manage_users descriptor for every
    // role/peer BEFORE execute, so even if such a descriptor were present it
    // could never run over the public API (T-190 boundary 1).
    const auto refusal = url_shortener::http::rest_policy_refusal(
        registry, "user.create", "t-1");
    BOOST_REQUIRE(refusal.has_value());
    BOOST_TEST(!refusal->ok);
    BOOST_CHECK(refusal->error.code
                == commands::CommandErrorCode::not_authorized);
}

BOOST_AUTO_TEST_CASE(read_only_admin_session_is_denied_with_one_audit_row)
{
    Store store;
    CommandRegistry registry;
    auto sink = std::make_shared<RecordingAuditSink>();
    registry.add(admin::makeUserCreateDescriptor(store.svc));
    registry.set_audit_sink(sink);

    CommandRequest req;
    req.v = 1;
    req.id = "t-1";
    req.command = "user.create";
    req.args_json =
        "{\"username\":\"viewer1\",\"password\":\"long enough pw1\",\"role\":"
        "\"admin\"}";
    commands::CallerContext caller;
    caller.principal = "viewer1";
    caller.control_set = ControlSet::User;  // read-only session
    caller.transport = "admin";
    const CommandResponse r = registry.execute(caller, req);

    BOOST_TEST(!r.ok);
    BOOST_CHECK(r.error.code == commands::CommandErrorCode::not_authorized);
    // No side effect: the user was not created.
    BOOST_TEST(!store.users.findByUsername("viewer1").has_value());
    // Exactly one audit row for the denied mutating attempt.
    BOOST_REQUIRE_EQUAL(sink->records.size(), 1U);
    BOOST_TEST(sink->records.front().outcome == "not_authorized");
}

BOOST_AUTO_TEST_CASE(secret_arg_on_job_descriptor_is_rejected_at_registration)
{
    CommandRegistry registry;
    commands::CommandDescriptor d;
    d.name = "evil.job";
    d.summary = "a job carrying a secret arg (must be rejected)";
    d.permission = commands::Permission::write;
    d.kind = commands::ExecutionKind::job;
    d.mutating = true;
    commands::ArgSpec secret_arg;
    secret_arg.name = "password";
    secret_arg.type = commands::ArgType::string;
    secret_arg.secret = true;
    d.args = {secret_arg};
    d.job_factory = [](const commands::CommandContext&,
                       const commands::ArgsView&)
        -> std::variant<commands::JobBody, commands::CommandError>
    { return commands::JobBody {}; };
    BOOST_CHECK_THROW(registry.add(std::move(d)), std::invalid_argument);
}
