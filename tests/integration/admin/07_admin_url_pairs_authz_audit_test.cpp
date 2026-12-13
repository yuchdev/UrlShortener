#define BOOST_TEST_MODULE admin_url_pairs_authz_audit_test
#include <chrono>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/i_admin_audit_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: integration (admin router + registry authorization + unified audit
// trail).
// Scenario: the url-pairs list route's authorization and audit behaviour (ADR
// 0004 §3/§5/§8). status=all / status=deleted raise link.list to `write`, so a
// read-only (User) session's request surfaces the command's not_authorized as
// the common envelope (403), while an Admin session is allowed. A successful
// read writes NO admin_audit_log row; an unauthenticated flood writes exactly
// one rate-bounded permission_denied row.
// Boundaries: User vs Admin for status=all/deleted; 0 rows after a success; 20
// no-session requests -> 1 denied row.
// On failure first check: link_status_permission (link_list_command.cpp),
// AdminSessionMiddleware deny path,
// PersistentAuditSink::recordTransportEventBounded.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using url_shortener::storage::AdminAuditPage;
using url_shortener::storage::AdminAuditQuery;
using url_shortener::storage::inmemory::InMemoryAdminAuditRepository;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

void createSchema(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS app_users ("
          "id TEXT PRIMARY KEY, username TEXT NOT NULL UNIQUE, "
          "password_hash TEXT NOT NULL, control_set TEXT NOT NULL, "
          "is_active INTEGER NOT NULL DEFAULT 1, created_at INTEGER NOT NULL, "
          "updated_at INTEGER NOT NULL, last_login_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_sessions ("
          "id TEXT PRIMARY KEY, user_id TEXT NOT NULL, client_id TEXT NULL, "
          "token_hash TEXT NOT NULL UNIQUE, created_at INTEGER NOT NULL, "
          "expires_at INTEGER NOT NULL, revoked_at INTEGER NULL, "
          "last_used_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_audit_log ("
          "id TEXT PRIMARY KEY, client_id TEXT NULL, username TEXT NULL, "
          "user_id TEXT NULL, action TEXT NOT NULL, result TEXT NOT NULL, "
          "reason TEXT NULL, created_at INTEGER NOT NULL)";
}

struct Harness
{
    soci::session db {soci::sqlite3, ":memory:"};
    UserCredentialsRepository users {db};
    AuthSessionRepository sessions {db};
    PasswordHasher hasher;
    TokenGenerator tokenGen;
    AuthAuditLogRepository audit {db};
    AuthBrokerService broker {
        users, sessions, hasher, tokenGen, audit, std::chrono::hours(8)};
    SystemClock clock;
    InMemoryRateLimiter limiter {clock};
    ServerConfig config;
    app::LinkBackendHandle backend;
    std::shared_ptr<admin::AdminAuthService> svc =
        std::make_shared<admin::AdminAuthService>(broker, limiter, 1000, 60);
    InMemoryAdminAuditRepository audit_repo;
    std::shared_ptr<admin::PersistentAuditSink> sink =
        std::make_shared<admin::PersistentAuditSink>(
            audit_repo, observability::Logger("test-admin-audit"));
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        users.createUser(
            "viewer", hasher.hashPassword("viewpw"), ControlSet::User);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";

        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        // The middleware records transport deny events into the same unified
        // trail; auth login/logout are NOT wired to it here, so only denies and
        // (non-existent) command mutations could appear - letting us assert a
        // clean read leaves the trail empty.
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc,
            composition::shareRegistry(runtime),
            config.admin,
            sink,
            "test-salt"));
    }

    void createLink(const std::string& slug, const std::string& url)
    {
        commands::CallerContext caller;
        caller.principal = "test";
        caller.control_set = ControlSet::Admin;
        caller.transport = "test";
        commands::args_builder args;
        args.add_string("target_url", url);
        args.add_string("slug", slug);
        commands::CommandRequest req;
        req.v = 1;
        req.id = "setup";
        req.command = "link.create";
        req.args_json = args.str();
        BOOST_REQUIRE(runtime->registry->execute(caller, req).ok);
    }

    bhttp::response<bhttp::string_body> dispatch(
        bhttp::request<bhttp::string_body>& req)
    {
        return router->dispatch(req, config, false, std::nullopt);
    }

    static bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                                  const std::string& target)
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }

    std::string login(const std::string& user, const std::string& pw)
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() =
            "{\"username\":\"" + user + "\",\"password\":\"" + pw + "\"}";
        r.prepare_payload();
        const auto res = dispatch(r);
        const auto header = res[bhttp::field::set_cookie];
        const std::string s(header.data(), header.size());
        const std::string key = "admin_session=";
        const auto pos = s.find(key);
        const auto start = pos + key.size();
        const auto end = s.find(';', start);
        return s.substr(start, end - start);
    }

    bhttp::response<bhttp::string_body> get(const std::string& token,
                                            const std::string& query)
    {
        auto r = req(bhttp::verb::get, "/admin/api/v1/url-pairs" + query);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatch(r);
    }

    std::size_t auditCount(const std::string& action)
    {
        AdminAuditQuery q;
        q.action = action;
        AdminAuditPage page;
        std::string err;
        BOOST_REQUIRE(audit_repo.query(q, &page, &err));
        return page.total;
    }

    std::size_t auditTotal()
    {
        AdminAuditQuery q;  // no filter -> everything
        AdminAuditPage page;
        std::string err;
        BOOST_REQUIRE(audit_repo.query(q, &page, &err));
        return page.total;
    }
};

}  // namespace

// status=all and status=deleted raise link.list to `write`; a read-only session
// is refused with the command's not_authorized surfaced as the common envelope
// (403), with no field leak.
BOOST_AUTO_TEST_CASE(readonly_session_status_all_deleted_is_403)
{
    Harness h;
    const std::string token = h.login("viewer", "viewpw");

    const auto all = h.get(token, "?status=all");
    BOOST_REQUIRE_EQUAL(all.result_int(), 403);
    BOOST_TEST(all.body().find("\"code\":\"not_authorized\"")
               != std::string::npos);

    const auto deleted = h.get(token, "?status=deleted");
    BOOST_REQUIRE_EQUAL(deleted.result_int(), 403);
    BOOST_TEST(deleted.body().find("\"code\":\"not_authorized\"")
               != std::string::npos);
}

// The same read-only session may list the default (active) status.
BOOST_AUTO_TEST_CASE(readonly_session_default_status_allowed)
{
    Harness h;
    const std::string token = h.login("viewer", "viewpw");
    const auto res = h.get(token, "?status=active");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
}

// An Admin session is allowed status=all.
BOOST_AUTO_TEST_CASE(admin_session_status_all_allowed)
{
    Harness h;
    const std::string token = h.login("admin", "secret");
    const auto res = h.get(token, "?status=all");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
}

// A successful authorized read writes no row into the unified admin_audit_log
// (list is a read command; the middleware records only deny/transport events,
// and login/logout are not wired to this trail here).
BOOST_AUTO_TEST_CASE(successful_read_writes_no_audit_row)
{
    Harness h;
    h.createLink("aud-1", "https://example.com/1");
    const std::string token = h.login("admin", "secret");
    BOOST_REQUIRE_EQUAL(h.get(token, "?q=aud-").result_int(), 200);
    BOOST_TEST(h.auditCount("link.list") == 0U);
    BOOST_TEST(h.auditTotal() == 0U);
}

// An unauthenticated flood on the route produces exactly one rate-bounded
// permission_denied row (CWE-770; the deny trail cannot be flooded).
BOOST_AUTO_TEST_CASE(unauthenticated_flood_writes_one_bounded_denied_row)
{
    Harness h;
    for (int i = 0; i < 20; ++i) {
        auto r = Harness::req(bhttp::verb::get, "/admin/api/v1/url-pairs");
        const auto res = h.dispatch(r);
        BOOST_REQUIRE_EQUAL(res.result_int(), 401);
    }
    BOOST_TEST(h.auditCount("permission_denied") == 1U);
}
