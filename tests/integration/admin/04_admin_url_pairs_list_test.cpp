#define BOOST_TEST_MODULE admin_url_pairs_list_test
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
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"

// Test type: integration (admin router over the full auth stack + command
// registry + shared link store).
// Scenario: GET /admin/api/v1/url-pairs -> link.list through the query
// translator (ADR 0004 §7). Success envelope {items,total,page,page_size};
// invalid page_size=0, unknown sort_by, over-long q, and anonymous access all
// answered with the common error envelope (400/400/400/401).
// On failure first check: AdminCommandEndpoints::runListRoute,
// AdminQueryTranslator, and the link.list descriptor (link_list_command.cpp).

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
        std::make_shared<admin::AdminAuthService>(broker, limiter, 100, 60);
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

        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc, composition::shareRegistry(runtime), config.admin));
    }

    // Create a link directly through the shared registry as a local Admin
    // (populates the same store the admin url-pairs list reads).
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
        const auto res = runtime->registry->execute(caller, req);
        BOOST_REQUIRE_MESSAGE(res.ok,
                              "link.create failed: " + res.error.message);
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

    std::string login()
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
        return s.substr(start, end - start);
    }

    bhttp::response<bhttp::string_body> getUrlPairs(const std::string& token,
                                                    const std::string& query)
    {
        auto r = req(bhttp::verb::get, "/admin/api/v1/url-pairs" + query);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatch(r);
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(url_pairs_list_returns_page_envelope)
{
    Harness h;
    h.createLink("upt-alpha", "https://example.com/a");
    h.createLink("upt-beta", "https://example.com/b");

    const std::string token = h.login();
    // Filter by the unique slug token so the count is deterministic even if the
    // process-global in-memory store carried links from another case.
    const auto res = h.getUrlPairs(
        token,
        "?page=1&page_size=50&sort_by=created_at&sort_direction=desc"
        "&q=upt-");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    const std::string& body = res.body();
    BOOST_TEST(body.find("\"items\":[") != std::string::npos);
    BOOST_TEST(body.find("\"total\":2") != std::string::npos);
    BOOST_TEST(body.find("\"page\":1") != std::string::npos);
    BOOST_TEST(body.find("\"page_size\":50") != std::string::npos);
    BOOST_TEST(body.find("upt-alpha") != std::string::npos);
    BOOST_TEST(body.find("upt-beta") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(page_size_capped_echoes_applied_value)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.getUrlPairs(token, "?page=1&page_size=10000");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"page_size\":500") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(invalid_page_size_zero_is_400)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.getUrlPairs(token, "?page_size=0");
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(unknown_sort_by_is_400)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.getUrlPairs(token, "?sort_by=nope&sort_direction=asc");
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(over_long_q_is_400)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.getUrlPairs(token, "?q=" + std::string(129, 'a'));
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(unknown_parameter_is_400)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.getUrlPairs(token, "?bogus=1");
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(duplicate_parameter_is_400)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.getUrlPairs(token, "?page=1&page=2");
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
}

BOOST_AUTO_TEST_CASE(anonymous_request_is_401)
{
    Harness h;
    auto r = Harness::req(bhttp::verb::get, "/admin/api/v1/url-pairs");
    const auto res = h.dispatch(r);
    BOOST_REQUIRE_EQUAL(res.result_int(), 401);
    BOOST_TEST(res.body().find("\"code\":\"not_authenticated\"")
               != std::string::npos);
}
