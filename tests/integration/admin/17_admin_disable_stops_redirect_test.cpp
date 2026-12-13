#define BOOST_TEST_MODULE admin_disable_stops_redirect_test
#include <chrono>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/handlers/redirect_handlers.hpp"
#include "url_shortener/http/route_context.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"

// Test type: integration (cross-listener: admin disable -> public redirect,
// T-161).
// Scenario: the admin PATCH (admin thread) and the public redirect handler both
// operate on the SAME process-wide link store (app::LinkBackend::store()). A
// link resolves (301/302) through the public redirect path, is disabled via the
// admin route, and the public path then refuses it (410 link_disabled); the
// cache-aside invalidation happens inside ILinkStore::update, so with the
// in-memory backend (cache == authoritative store) the disable is visible on
// the public path immediately. Re-enabling restores the redirect. Boundaries:
// active -> disabled -> active across the two listeners. On failure first
// check: AdminCommandEndpoints::runMutationRoute,
// LinkCommandService::SetLinkEnabled/UpdateLink, handlePrefixedRedirect
// (resolveLinkStatus).

namespace bhttp = boost::beast::http;
using namespace url_shortener;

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

std::string extractField(const std::string& body, const std::string& key)
{
    const std::string probe = "\"" + key + "\":\"";
    const auto pos = body.find(probe);
    if (pos == std::string::npos) {
        return {};
    }
    const auto start = pos + probe.size();
    const auto end = body.find('"', start);
    return body.substr(start, end - start);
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
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        // Keep the redirect path free of analytics side effects in this test.
        config.analytics_enabled = false;

        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc, composition::shareRegistry(runtime), config.admin));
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

    struct Session
    {
        std::string cookie;
        std::string csrf;
    };

    Session login()
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
        r.prepare_payload();
        const auto res = dispatch(r);
        const auto header = res[bhttp::field::set_cookie];
        const std::string s(header.data(), header.size());
        const std::string key = "admin_session=";
        const auto pos = s.find(key);
        const auto start = pos + key.size();
        const auto end = s.find(';', start);
        Session out;
        out.cookie = s.substr(start, end - start);
        out.csrf = extractField(res.body(), "csrf_token");
        return out;
    }

    bhttp::response<bhttp::string_body> patch(const Session& ses,
                                              const std::string& slug,
                                              const std::string& body)
    {
        auto r = req(bhttp::verb::patch, "/admin/api/v1/url-pairs/" + slug);
        r.set(bhttp::field::cookie, "admin_session=" + ses.cookie);
        r.set(bhttp::field::content_type, "application/json");
        r.set("X-CSRF-Token", ses.csrf);
        r.body() = body;
        r.prepare_payload();
        return dispatch(r);
    }

    // Resolve the slug through the PUBLIC redirect fast path (same store).
    int publicRedirect(const std::string& slug)
    {
        bhttp::request<bhttp::string_body> r {
            bhttp::verb::get, "/r/" + slug, 11};
        r.set(bhttp::field::host, "127.0.0.1:8000");
        http::RouteContext ctx;
        ctx.path_params["slug"] = slug;
        const auto res = http::handlePrefixedRedirect(r, config, false, ctx);
        return res.result_int();
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(admin_disable_stops_public_redirect_then_enable_restores)
{
    Harness h;
    h.createLink("redir-1", "https://example.com/dest");
    const auto ses = h.login();

    // 1. Active: the public redirect path issues a 301/302.
    const int before = h.publicRedirect("redir-1");
    BOOST_TEST((before == 301 || before == 302));

    // 2. Disable via the admin PATCH route.
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "redir-1", "{\"enabled\":false}").result_int(), 200);

    // 3. The public path now refuses with the disabled response (410), not a
    //    redirect — the cache-aside invalidation crossed to the public reader
    //    (in-memory backend: cache == store, so immediately).
    BOOST_TEST(h.publicRedirect("redir-1") == 410);

    // 4. Re-enable restores the redirect.
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "redir-1", "{\"enabled\":true}").result_int(), 200);
    const int after = h.publicRedirect("redir-1");
    BOOST_TEST((after == 301 || after == 302));
}
