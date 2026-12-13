#define BOOST_TEST_MODULE admin_url_pairs_mutation_concurrency_test
#include <atomic>
#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <thread>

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

// Test type: integration (concurrency; write path, ADR 0004 §1, T-162 audit of
// the WRITE path).
// Scenario: the admin PATCH disable/enable toggles run on one thread while the
// public side resolves the same slug through the redirect fast path and runs
// registry updates against the SAME process-wide link store. Proves the shared
// store/cache/registry are safe under concurrent admin-write +
// public-read/write with non-vacuous assertions (both enabled and disabled
// states are observed on the public reader; every admin toggle and public
// update succeeds). Boundaries: a loop of toggles vs a loop of public resolves
// + updates. On failure first check: AdminCommandEndpoints::runMutationRoute,
// the link-store thread-safety notes (repository_link_store /
// in_memory_metadata_repository).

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

commands::CallerContext localAdmin()
{
    commands::CallerContext caller;
    caller.principal = "test";
    caller.control_set = ControlSet::Admin;
    caller.transport = "test";
    return caller;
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
    std::shared_ptr<composition::CommandRuntime> admin_runtime;
    std::shared_ptr<composition::CommandRuntime> public_runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        config.analytics_enabled = false;
        // This test deliberately hammers one session far past the mutation
        // budget, so disable the throttle here (the budget is exercised by the
        // unit test 25_admin_mutation_route_test).
        config.admin.admin_mutation_rate_limit = 0;

        composition::CommandRuntimeOptions admin_opts;
        admin_opts.admin = admin::AdminRuntimeServices {&broker};
        admin_runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, admin_opts));
        public_runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(
                config, backend, composition::CommandRuntimeOptions {}));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc, composition::shareRegistry(admin_runtime), config.admin));
    }

    void createLink(const std::string& slug, const std::string& url)
    {
        commands::args_builder args;
        args.add_string("target_url", url);
        args.add_string("slug", slug);
        commands::CommandRequest req;
        req.v = 1;
        req.id = "setup";
        req.command = "link.create";
        req.args_json = args.str();
        BOOST_REQUIRE(public_runtime->registry->execute(localAdmin(), req).ok);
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

    int patch(const Session& ses,
              const std::string& slug,
              const std::string& body)
    {
        auto r = req(bhttp::verb::patch, "/admin/api/v1/url-pairs/" + slug);
        r.set(bhttp::field::cookie, "admin_session=" + ses.cookie);
        r.set(bhttp::field::content_type, "application/json");
        r.set("X-CSRF-Token", ses.csrf);
        r.body() = body;
        r.prepare_payload();
        return dispatch(r).result_int();
    }

    int publicRedirect(const std::string& slug)
    {
        bhttp::request<bhttp::string_body> r {
            bhttp::verb::get, "/r/" + slug, 11};
        r.set(bhttp::field::host, "127.0.0.1:8000");
        http::RouteContext ctx;
        ctx.path_params["slug"] = slug;
        return http::handlePrefixedRedirect(r, config, false, ctx).result_int();
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(admin_toggle_concurrent_with_public_resolve_and_update)
{
    Harness h;
    h.createLink("tog-1", "https://example.com/dest");
    const auto ses = h.login();

    constexpr int k_toggles = 300;
    std::atomic<bool> toggler_failed {false};
    std::atomic<bool> toggler_done {false};

    // Admin side: toggle enabled false/true repeatedly; every PATCH must 200.
    std::thread toggler(
        [&]
        {
            for (int i = 0; i < k_toggles; ++i) {
                const bool enable = (i % 2) == 1;
                const std::string body =
                    enable ? "{\"enabled\":true}" : "{\"enabled\":false}";
                if (h.patch(ses, "tog-1", body) != 200) {
                    toggler_failed = true;
                    return;
                }
                std::this_thread::yield();
            }
            // Leave it enabled at the end for a deterministic final assertion.
            if (h.patch(ses, "tog-1", "{\"enabled\":true}") != 200) {
                toggler_failed = true;
                return;
            }
            toggler_done = true;
        });

    // Public side: resolve the redirect and run registry updates against the
    // same store; record the distinct redirect outcomes observed.
    std::atomic<bool> reader_failed {false};
    std::set<int> observed;
    int reads = 0;
    while (!toggler_done.load() || reads < 100) {
        const int status = h.publicRedirect("tog-1");
        if (status != 301 && status != 302 && status != 410) {
            reader_failed = true;
            break;
        }
        observed.insert(status);

        // Concurrent public write on the same store (tags replace).
        commands::args_builder update_args;
        update_args.add_string("slug", "tog-1");
        update_args.add_string_list("tags", {"r" + std::to_string(reads % 4)});
        commands::CommandRequest upd;
        upd.v = 1;
        upd.id = "u";
        upd.command = "link.update";
        upd.args_json = update_args.str();
        if (!h.public_runtime->registry->execute(localAdmin(), upd).ok) {
            reader_failed = true;
            break;
        }
        ++reads;
        std::this_thread::yield();
        if (reads > 100000) {
            break;  // safety valve
        }
    }

    toggler.join();
    BOOST_TEST(!toggler_failed.load());
    BOOST_TEST(!reader_failed.load());
    BOOST_TEST(toggler_done.load());
    // Non-vacuous: the public reader observed BOTH a redirect and a disabled
    // response while the admin thread toggled the shared store under it.
    BOOST_TEST(observed.size() >= 2U);

    // Deterministic final state: left enabled, so the public path redirects.
    const int final_status = h.publicRedirect("tog-1");
    BOOST_TEST((final_status == 301 || final_status == 302));
}
