#define BOOST_TEST_MODULE admin_username_token_test
#include <boost/test/unit_test.hpp>

#include <chrono>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/commands/user_commands.hpp"
#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/security/user_management_service.hpp"

// Test type: unit (T-191 `{username}` path-token kind + console-users routing).
// Scenario: the general token-kind mechanism validates a `{username}` segment
// with the canonical grammar WITHOUT case-folding (upper-case -> reject),
// refuses the reserved routing words, and shares the hostile-segment rejection
// with `{slug}` (which is unchanged). Console-users routes with a literal tail
// (`/{username}/disable`) dispatch; an upper-case username path is 400
// invalid_request before any command; the exact collection route coexists with
// the templates.
// Boundaries: canonical grammar; reserved words enable/disable/reset-password;
// uppercase; hostile encoded separators; unregistered kind.
// On failure first check: AdminCommandEndpoints::decodeTokenSegment and the
// token-kind table in admin_command_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using admin::AdminCommandEndpoints;

namespace
{

void createSchema(soci::session& db)
{
    db << "CREATE TABLE app_users (id TEXT PRIMARY KEY, username TEXT NOT NULL "
          "UNIQUE, password_hash TEXT NOT NULL, control_set TEXT NOT NULL "
          "CHECK(control_set IN('admin','user')), is_active INTEGER NOT NULL "
          "DEFAULT 1, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, "
          "last_login_at INTEGER NULL)";
    db << "CREATE TABLE auth_audit_log (id TEXT PRIMARY KEY, client_id TEXT "
          "NULL, username TEXT NULL, user_id TEXT NULL, action TEXT NOT NULL, "
          "result TEXT NOT NULL, reason TEXT NULL, created_at INTEGER NOT NULL)";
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
    commands::CommandRegistry registry;
    ServerConfig config;
    ManualClock clock {std::chrono::system_clock::from_time_t(1'700'000'000)};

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

    AdminCommandEndpoints build()
    {
        return AdminCommandEndpoints(registry, config.admin, clock);
    }

    commands::CallerContext admin() const
    {
        commands::CallerContext c;
        c.principal = "rootadmin";
        c.control_set = ControlSet::Admin;
        c.transport = "admin";
        return c;
    }

    bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                           const std::string& target,
                                           const std::string& body = "") const
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        if (!body.empty()) {
            r.body() = body;
            r.prepare_payload();
        }
        return r;
    }
};

}  // namespace

// --- decodeTokenSegment: the {username} grammar and shared decode -----------

BOOST_AUTO_TEST_CASE(username_token_accepts_canonical)
{
    std::string out;
    BOOST_TEST(AdminCommandEndpoints::decodeTokenSegment("username", "alice",
                                                         &out));
    BOOST_TEST(out == "alice");
    BOOST_TEST(AdminCommandEndpoints::decodeTokenSegment("username", "a.b_c-9",
                                                         &out));
    BOOST_TEST(out == "a.b_c-9");
}

BOOST_AUTO_TEST_CASE(username_token_rejects_uppercase_and_reserved)
{
    std::string out;
    // NOT case-folded in the path: an upper-case segment is rejected (400).
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment("username", "Alice",
                                                          &out));
    // Reserved routing words.
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment("username", "enable",
                                                          &out));
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment("username", "disable",
                                                          &out));
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment(
        "username", "reset-password", &out));
    // Grammar: too short, leading punctuation.
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment("username", "ab",
                                                          &out));
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment("username", "-bad",
                                                          &out));
    // Shared hostile-segment rejection (as for {slug}).
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment("username", "a%2fb",
                                                          &out));
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment("username", "a%00b",
                                                          &out));
}

BOOST_AUTO_TEST_CASE(slug_token_unchanged_and_unknown_kind_rejected)
{
    std::string out;
    // {slug} behaviour is byte-for-byte preserved through the shared mechanism.
    BOOST_TEST(AdminCommandEndpoints::decodeTokenSegment("slug", "abc", &out));
    BOOST_TEST(out == "abc");
    BOOST_TEST(AdminCommandEndpoints::decodeSlugSegment("a_b-9", &out));
    BOOST_TEST(out == "a_b-9");
    // An unregistered kind (e.g. Task 05.0's `{id}` before it is added) fails
    // closed.
    BOOST_TEST(!AdminCommandEndpoints::decodeTokenSegment("id", "abc", &out));
}

// --- dispatch: console-users routing with a literal tail --------------------

BOOST_AUTO_TEST_CASE(disable_route_with_literal_tail_dispatches)
{
    Fixture f;
    auto ep = f.build();
    // Seed a user so the disable actually resolves (proves routing reached the
    // command, not a 404/405).
    AccessGuard guard(ControlSet::Admin);
    f.svc.createUser(guard, "viewer1", "long enough pw1", ControlSet::User);

    auto r = f.req(bhttp::verb::post,
                   "/admin/api/v1/console-users/viewer1/disable", "{}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body().find("\"status\":\"disabled\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(uppercase_username_path_is_400_before_command)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(bhttp::verb::post,
                   "/admin/api/v1/console-users/Viewer1/disable", "{}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
    BOOST_TEST(res->body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(set_role_patch_template_dispatches)
{
    Fixture f;
    auto ep = f.build();
    AccessGuard guard(ControlSet::Admin);
    f.svc.createUser(guard, "viewer1", "long enough pw1", ControlSet::User);

    auto r = f.req(bhttp::verb::patch, "/admin/api/v1/console-users/viewer1",
                   "{\"role\":\"admin\"}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body().find("\"role\":\"admin\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(collection_create_route_is_distinct_from_templates)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.req(
        bhttp::verb::post, "/admin/api/v1/console-users",
        "{\"username\":\"viewer9\",\"password\":\"long enough pw1\",\"role\":"
        "\"read-only\"}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body().find("\"username\":\"viewer9\"")
               != std::string::npos);
}
