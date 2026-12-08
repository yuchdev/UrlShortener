#define BOOST_TEST_MODULE admin_audit_list_command
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/admin/commands/audit_commands.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: unit (the audit.list descriptor + its privacy-reduced projection).
// Scenario: execute audit.list against an in-memory trail and assert the
//   console projection (AuditView) key set, the never-returned source_ip_hash
//   (T-193), the fields-name parsing from metadata_json (empty on malformed),
//   the attacker-seeded-string handling as escaped text (T-197), the Admin-only
//   gate (T-192) and the append-only command surface (T-199).
// Boundaries: malformed metadata, hostile username, read-only denial, no
//   audit-mutation command in the admin registry.
// On failure first check: makeAuditListDescriptor's auditViewJson projection
// and
//   registerAdminCommands' audit.list wiring.

using url_shortener::commands::CallerContext;
using url_shortener::commands::CommandError;
using url_shortener::commands::CommandErrorCode;
using url_shortener::commands::CommandRegistry;
using url_shortener::commands::CommandRequest;
using url_shortener::commands::CommandResponse;
using url_shortener::storage::AdminAuditRecord;
using url_shortener::storage::inmemory::InMemoryAdminAuditRepository;

namespace
{

CallerContext admin_caller()
{
    CallerContext c;
    c.principal = "admin";
    c.control_set = ControlSet::Admin;
    c.transport = "admin";
    return c;
}

CallerContext user_caller()
{
    CallerContext c;
    c.principal = "viewer";
    c.control_set = ControlSet::User;
    c.transport = "admin";
    return c;
}

CommandResponse run(CommandRegistry& registry,
                    const CallerContext& caller,
                    const std::string& args_json)
{
    CommandRequest req;
    req.v = 1;
    req.id = "r1";
    req.command = "audit.list";
    req.args_json = args_json;
    return registry.execute(caller, req);
}

// An admin registry with ONLY the audit trail wired (no user/analytics), so
// audit.list and auth.me are the registered admin commands. The registry is
// non-copyable, so it is owned in place here.
struct Registry
{
    InMemoryAdminAuditRepository& repo;
    CommandRegistry registry;

    explicit Registry(InMemoryAdminAuditRepository& r)
        : repo(r)
    {
        url_shortener::admin::AdminRuntimeServices services;
        services.audit = &repo;
        url_shortener::admin::registerAdminCommands(
            registry, services, nullptr);
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(projection_has_exactly_the_console_keys_and_no_source_hash)
{
    InMemoryAdminAuditRepository repo;
    std::string error;

    AdminAuditRecord cmd;
    cmd.occurred_at = 100;
    cmd.console_user = "admin";
    cmd.transport = "admin";
    cmd.action = "user.create";
    cmd.target_id = "u-1";
    cmd.result = "ok";
    cmd.metadata_json = std::string("{\"fields\":[\"password\",\"role\"]}");
    BOOST_REQUIRE(repo.append(cmd, &error));

    Registry reg(repo);
    const CommandResponse res = run(reg.registry, admin_caller(), "{}");
    BOOST_REQUIRE(res.ok);

    const std::string& body = res.result_json;
    BOOST_TEST(body.find("\"occurred_at\":100") != std::string::npos);
    BOOST_TEST(body.find("\"console_user\":\"admin\"") != std::string::npos);
    BOOST_TEST(body.find("\"transport\":\"admin\"") != std::string::npos);
    BOOST_TEST(body.find("\"action\":\"user.create\"") != std::string::npos);
    BOOST_TEST(body.find("\"target_id\":\"u-1\"") != std::string::npos);
    BOOST_TEST(body.find("\"result\":\"ok\"") != std::string::npos);
    // fields = argument NAMES parsed from metadata_json.fields.
    BOOST_TEST(body.find("\"fields\":[\"password\",\"role\"]")
               != std::string::npos);
    BOOST_TEST(body.find("\"source_present\":false") != std::string::npos);
    BOOST_TEST(body.find("\"total\":1") != std::string::npos);
    // Absent optionals are omitted (never null).
    BOOST_TEST(body.find("\"request_id\"") == std::string::npos);
    BOOST_TEST(body.find("\"target_type\"") == std::string::npos);
    BOOST_TEST(body.find("null") == std::string::npos);
    // The source hash key is NEVER present.
    BOOST_TEST(body.find("source_ip_hash") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(source_hash_value_is_never_returned_presence_only)
{
    InMemoryAdminAuditRepository repo;
    std::string error;

    AdminAuditRecord ev;
    ev.occurred_at = 200;
    ev.console_user = "someone";
    ev.transport = "admin";
    ev.action = "login.failure";
    ev.target_type = "session";
    ev.result = "failure";
    ev.source_ip_hash = std::string("deadbeefcafef00ddeadbeefcafef00d");
    ev.request_id = std::string("req-xyz");
    BOOST_REQUIRE(repo.append(ev, &error));

    Registry reg(repo);
    const CommandResponse res = run(reg.registry, admin_caller(), "{}");
    BOOST_REQUIRE(res.ok);

    const std::string& body = res.result_json;
    BOOST_TEST(body.find("\"source_present\":true") != std::string::npos);
    BOOST_TEST(body.find("\"request_id\":\"req-xyz\"") != std::string::npos);
    BOOST_TEST(body.find("\"target_type\":\"session\"") != std::string::npos);
    // The HMAC value never appears, truncated or otherwise.
    BOOST_TEST(body.find("deadbeef") == std::string::npos);
    BOOST_TEST(body.find("source_ip_hash") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(malformed_metadata_yields_empty_fields_never_raw_json)
{
    InMemoryAdminAuditRepository repo;
    std::string error;

    AdminAuditRecord r;
    r.occurred_at = 300;
    r.console_user = "admin";
    r.transport = "admin";
    r.action = "user.disable";
    r.result = "ok";
    // Not an array, and a non-token element: both must yield an empty array,
    // never the raw metadata JSON.
    r.metadata_json = std::string("{\"fields\":\"not-an-array\"}");
    BOOST_REQUIRE(repo.append(r, &error));

    Registry reg(repo);
    const CommandResponse res = run(reg.registry, admin_caller(), "{}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"fields\":[]") != std::string::npos);
    BOOST_TEST(res.result_json.find("not-an-array") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(attacker_seeded_username_is_escaped_text_only)
{
    InMemoryAdminAuditRepository repo;
    std::string error;

    // Unauthenticated attacker seeds a failed-login username (T-197). The
    // adapter strips control bytes + caps at write time; audit.list returns it
    // as JSON-escaped text (not raw), and never as a field name.
    std::string hostile = "<img src=x onerror=1>";
    hostile.push_back('\x01');  // control byte, stripped at write time
    hostile.push_back('"');  // quote, must be JSON-escaped on output

    AdminAuditRecord r;
    r.occurred_at = 400;
    r.console_user = hostile;
    r.transport = "admin";
    r.action = "login.failure";
    r.result = "failure";
    // A hostile, non-token "field name" must be dropped from fields entirely.
    r.metadata_json = std::string("{\"fields\":[\"<script>\",\"ok_name\"]}");
    BOOST_REQUIRE(repo.append(r, &error));

    Registry reg(repo);
    const CommandResponse res = run(reg.registry, admin_caller(), "{}");
    BOOST_REQUIRE(res.ok);

    const std::string& body = res.result_json;
    // No raw control byte leaks into the body.
    BOOST_TEST(body.find('\x01') == std::string::npos);
    // The quote is JSON-escaped (\" present as an escape, never a bare break).
    BOOST_TEST(body.find("\\\"") != std::string::npos);
    // The visible text is preserved as data.
    BOOST_TEST(body.find("<img src=x onerror=1>") != std::string::npos);
    // Only the valid argument-name token survives in fields.
    BOOST_TEST(body.find("\"fields\":[\"ok_name\"]") != std::string::npos);
    BOOST_TEST(body.find("<script>") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(read_only_session_is_refused_not_authorized)
{
    InMemoryAdminAuditRepository repo;
    std::string error;
    AdminAuditRecord r;
    r.occurred_at = 500;
    r.console_user = "admin";
    r.transport = "admin";
    r.action = "user.create";
    r.result = "ok";
    repo.append(r, &error);

    Registry reg(repo);
    const CommandResponse res = run(reg.registry, user_caller(), "{}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::not_authorized));
    // The repository was never read into the (empty) response body.
    BOOST_TEST(res.result_json.empty());
}

BOOST_AUTO_TEST_CASE(admin_registry_has_no_audit_mutation_command)
{
    InMemoryAdminAuditRepository repo;
    Registry reg(repo);

    bool has_audit_list = false;
    for (const auto* d : reg.registry.list()) {
        // audit.list is the ONLY audit.* command (append-only command surface,
        // T-199): no audit.delete / audit.update / audit.purge exists.
        if (d->name == "audit.list") {
            has_audit_list = true;
            BOOST_TEST(!d->mutating);
            BOOST_TEST((d->permission
                        == url_shortener::commands::Permission::manage_users));
        }
        const bool is_other_audit =
            d->name.rfind("audit.", 0) == 0 && d->name != "audit.list";
        BOOST_TEST(!is_other_audit,
                   "unexpected audit mutation command: " << d->name);
    }
    BOOST_TEST(has_audit_list);
}
