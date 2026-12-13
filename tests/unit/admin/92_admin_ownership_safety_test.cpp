#define BOOST_TEST_MODULE admin_ownership_safety_test
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_registry.hpp"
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
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: unit (admin HTTP layer over an in-memory auth stack).
// Scenario: the shared-ownership redesign of the admin router layer
// (ARCHITECTURE.md "Admin listener ownership") - every component rejects a
// null collaborator at construction, AdminRouter is move-only, shareRegistry
// keeps the WHOLE CommandRuntime alive, and a router keeps working after every
// external handle to its auth service / runtime / clock was released (the
// former "must outlive" contract is now enforced by ownership, not by
// declaration order).
// On failure first check: the shared_ptr members + null checks in
// AdminSessionMiddleware / AdminAuthEndpoints / AdminCommandEndpoints,
// AdminRouterBuilder::buildAdminRouter, and composition::shareRegistry.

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

// The broker-level dependencies stay plain members (in production they are
// owned by AdminStack, declared before the service). Everything the HTTP layer
// co-owns is handed out as a shared_ptr the test can drop.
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
    SystemClock limiter_clock;
    InMemoryRateLimiter limiter {limiter_clock};
    ServerConfig config;
    app::LinkBackendHandle backend;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
    }

    std::shared_ptr<admin::AdminAuthService> makeService()
    {
        return std::make_shared<admin::AdminAuthService>(
            broker, limiter, 100, 60);
    }

    std::shared_ptr<composition::CommandRuntime> makeRuntime()
    {
        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        return std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
    }

    static bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                                  const std::string& target)
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }

    static bhttp::request<bhttp::string_body> loginReq()
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = R"({"username":"admin","password":"secret"})";
        r.prepare_payload();
        return r;
    }
};

// Extracts the `admin_session=<token>` pair from a login Set-Cookie header.
std::string sessionCookiePair(const bhttp::response<bhttp::string_body>& res)
{
    const auto it = res.find(bhttp::field::set_cookie);
    if (it == res.end()) {
        return {};
    }
    const std::string value(it->value());
    return value.substr(0, value.find(';'));
}

std::size_t auditCount(storage::IAdminAuditRepository& repository,
                       const std::string& action = {})
{
    storage::AdminAuditQuery query;
    if (!action.empty()) {
        query.action = action;
    }
    storage::AdminAuditPage page;
    std::string error;
    BOOST_REQUIRE(repository.query(query, &page, &error));
    return page.total;
}

}  // namespace

// AdminRouter can never be copied (no stray copy can split the graph), only
// moved into AdminHttpServer.
static_assert(!std::is_copy_constructible_v<admin::AdminRouter>);
static_assert(!std::is_copy_assignable_v<admin::AdminRouter>);
static_assert(std::is_move_constructible_v<admin::AdminRouter>);

BOOST_AUTO_TEST_CASE(components_reject_null_collaborators)
{
    Harness h;
    auto svc = h.makeService();
    auto runtime = h.makeRuntime();
    auto registry = composition::shareRegistry(runtime);
    const auto clock = admin::defaultAdminClockPtr();

    BOOST_CHECK_THROW(admin::AdminSessionMiddleware(nullptr, h.config.admin),
                      std::invalid_argument);
    BOOST_CHECK_THROW(
        admin::AdminSessionMiddleware(svc, h.config.admin, nullptr),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        admin::AdminAuthEndpoints(nullptr, registry, h.config.admin),
        std::invalid_argument);
    BOOST_CHECK_THROW(admin::AdminAuthEndpoints(svc, nullptr, h.config.admin),
                      std::invalid_argument);
    BOOST_CHECK_THROW(
        admin::AdminCommandEndpoints(nullptr, h.config.admin, clock),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        admin::AdminCommandEndpoints(registry, h.config.admin, nullptr),
        std::invalid_argument);

    using admin::AdminRouterBuilder;
    BOOST_CHECK_THROW(
        AdminRouterBuilder::buildAdminRouter(nullptr, registry, h.config.admin),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        AdminRouterBuilder::buildAdminRouter(svc, nullptr, h.config.admin),
        std::invalid_argument);
    BOOST_CHECK_THROW(AdminRouterBuilder::buildAdminRouter(
                          svc, registry, h.config.admin, nullptr, {}, nullptr),
                      std::invalid_argument);

    // The happy path with every collaborator present constructs fine.
    BOOST_CHECK_NO_THROW(
        AdminRouterBuilder::buildAdminRouter(svc, registry, h.config.admin));
}

BOOST_AUTO_TEST_CASE(share_registry_rejects_null_and_keeps_runtime_alive)
{
    BOOST_CHECK_THROW(composition::shareRegistry(nullptr),
                      std::invalid_argument);
    BOOST_CHECK_THROW(composition::shareRegistry(
                          std::make_shared<composition::CommandRuntime>()),
                      std::invalid_argument);

    Harness h;
    auto runtime = h.makeRuntime();
    const std::weak_ptr<composition::CommandRuntime> watch = runtime;
    commands::CommandRegistry* const raw = runtime->registry.get();

    std::shared_ptr<commands::CommandRegistry> registry =
        composition::shareRegistry(runtime);
    BOOST_TEST(registry.get() == raw);

    // Dropping the caller's runtime handle must NOT destroy the runtime: the
    // aliased registry handle owns the whole struct (registry + every object
    // its handlers borrow).
    runtime.reset();
    BOOST_TEST(!watch.expired());
    BOOST_TEST(registry->find("auth.me") != nullptr);

    registry.reset();
    BOOST_TEST(watch.expired());
}

BOOST_AUTO_TEST_CASE(default_clock_handle_is_shared_static_and_non_owning)
{
    const auto a = admin::defaultAdminClockPtr();
    const auto b = admin::defaultAdminClockPtr();
    BOOST_REQUIRE(a != nullptr);
    BOOST_TEST(a.get() == b.get());
    BOOST_TEST(a.get() == &admin::defaultAdminClock());
}

BOOST_AUTO_TEST_CASE(router_outlives_every_external_handle)
{
    Harness h;
    auto svc = h.makeService();
    auto runtime = h.makeRuntime();
    auto clock = std::make_shared<ManualClock>(std::chrono::system_clock::now());

    const std::weak_ptr<admin::AdminAuthService> svc_watch = svc;
    const std::weak_ptr<composition::CommandRuntime> runtime_watch = runtime;
    const std::weak_ptr<ManualClock> clock_watch = clock;

    std::optional<admin::AdminRouter> router;
    router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
        svc, composition::shareRegistry(runtime), h.config.admin, nullptr, {},
        clock));

    // Release every handle the caller holds. Under the former reference-based
    // design this was a use-after-free; now the router co-owns them.
    svc.reset();
    runtime.reset();
    clock.reset();
    BOOST_TEST(!svc_watch.expired());
    BOOST_TEST(!runtime_watch.expired());
    BOOST_TEST(!clock_watch.expired());

    // login (AdminAuthService) and me (registry `auth.me` + middleware clock)
    // still work end to end through the router.
    auto login_req = Harness::loginReq();
    const auto login = router->dispatch(login_req, h.config, false, std::nullopt);
    BOOST_TEST(login.result_int() == 200U);
    const std::string cookie = sessionCookiePair(login);
    BOOST_REQUIRE(cookie.rfind("admin_session=", 0) == 0);

    auto me_req = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me_req.set(bhttp::field::cookie, cookie);
    const auto me = router->dispatch(me_req, h.config, false, std::nullopt);
    BOOST_TEST(me.result_int() == 200U);
    BOOST_TEST(me.body().find("\"username\":\"admin\"") != std::string::npos);
    BOOST_TEST(me.body().find("\"csrf_token\"") != std::string::npos);

    // Moving the router transfers ownership intact (AdminHttpServer path).
    admin::AdminRouter moved = std::move(*router);
    router.reset();
    BOOST_TEST(!svc_watch.expired());
    auto me_again = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me_again.set(bhttp::field::cookie, cookie);
    BOOST_TEST(moved.dispatch(me_again, h.config, false, std::nullopt)
                   .result_int()
               == 200U);
}

BOOST_AUTO_TEST_CASE(destroying_router_releases_the_dependency_graph)
{
    Harness h;
    std::weak_ptr<admin::AdminAuthService> svc_watch;
    std::weak_ptr<composition::CommandRuntime> runtime_watch;
    {
        auto svc = h.makeService();
        auto runtime = h.makeRuntime();
        svc_watch = svc;
        runtime_watch = runtime;
        admin::AdminRouter router = admin::AdminRouterBuilder::buildAdminRouter(
            std::move(svc), composition::shareRegistry(runtime),
            h.config.admin);
        runtime.reset();
        BOOST_TEST(!svc_watch.expired());
        BOOST_TEST(!runtime_watch.expired());
    }
    // No leak / cycle: the last owner was the router.
    BOOST_TEST(svc_watch.expired());
    BOOST_TEST(runtime_watch.expired());
}

BOOST_AUTO_TEST_CASE(auth_service_co_owns_audit_sink)
{
    Harness h;
    auto svc = h.makeService();
    storage::inmemory::InMemoryAdminAuditRepository repository;
    auto sink = std::make_shared<admin::PersistentAuditSink>(
        repository, observability::Logger("ownership-test"));
    const std::weak_ptr<admin::PersistentAuditSink> sink_watch = sink;
    svc->setAuditTrail(sink, "");

    const admin::LoginOutcome login = svc->login("127.0.0.1", "admin", "secret");
    BOOST_REQUIRE(login.ok);
    sink.reset();
    BOOST_TEST(!sink_watch.expired());

    svc->logout(login.raw_token, "127.0.0.1", "admin");
    BOOST_TEST(auditCount(repository, "logout") == 1U);
    const std::size_t rows_before_disable = auditCount(repository);

    svc->setAuditTrail(nullptr, "");
    BOOST_TEST(sink_watch.expired());
    svc->logout(login.raw_token, "127.0.0.1", "admin");
    BOOST_TEST(auditCount(repository) == rows_before_disable);
}

BOOST_AUTO_TEST_CASE(middleware_co_owns_audit_sink_and_null_disables_it)
{
    Harness h;
    auto svc = h.makeService();
    storage::inmemory::InMemoryAdminAuditRepository repository;
    auto sink = std::make_shared<admin::PersistentAuditSink>(
        repository, observability::Logger("ownership-test"));
    const std::weak_ptr<admin::PersistentAuditSink> sink_watch = sink;
    admin::AdminSessionMiddleware middleware(svc, h.config.admin);
    middleware.setAuditTrail(sink, "");

    sink.reset();
    BOOST_TEST(!sink_watch.expired());
    const auto request = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    const auto denied = middleware.authorize(request, std::nullopt, false);
    BOOST_TEST(!denied.authorized);
    BOOST_TEST(auditCount(repository, "permission_denied") == 1U);

    middleware.setAuditTrail(nullptr, "");
    BOOST_TEST(sink_watch.expired());
    (void)middleware.authorize(request, std::nullopt, false);
    BOOST_TEST(auditCount(repository, "permission_denied") == 1U);
}

BOOST_AUTO_TEST_CASE(command_endpoints_co_own_collaborators_across_move)
{
    Harness h;
    storage::inmemory::InMemoryAdminAuditRepository repository;
    auto registry = std::make_shared<commands::CommandRegistry>();
    auto clock = std::make_shared<ManualClock>(std::chrono::system_clock::now());
    auto sink = std::make_shared<admin::PersistentAuditSink>(
        repository, observability::Logger("ownership-test"));
    const std::weak_ptr<commands::CommandRegistry> registry_watch = registry;
    const std::weak_ptr<const IClock> clock_watch = clock;
    const std::weak_ptr<admin::PersistentAuditSink> sink_watch = sink;

    {
        admin::AdminCommandEndpoints endpoints(
            registry, h.config.admin, clock, sink);
        registry.reset();
        clock.reset();
        sink.reset();
        BOOST_TEST(!registry_watch.expired());
        BOOST_TEST(!clock_watch.expired());
        BOOST_TEST(!sink_watch.expired());

        {
            admin::AdminCommandEndpoints moved(std::move(endpoints));
            BOOST_TEST(!registry_watch.expired());
            BOOST_TEST(!clock_watch.expired());
            BOOST_TEST(!sink_watch.expired());
        }
        BOOST_TEST(registry_watch.expired());
        BOOST_TEST(clock_watch.expired());
        BOOST_TEST(sink_watch.expired());
    }
}

BOOST_AUTO_TEST_CASE(router_co_owned_sink_records_denies)
{
    Harness h;
    auto svc = h.makeService();
    auto runtime = h.makeRuntime();
    storage::inmemory::InMemoryAdminAuditRepository repository;
    auto sink = std::make_shared<admin::PersistentAuditSink>(
        repository, observability::Logger("ownership-test"));
    const std::weak_ptr<admin::PersistentAuditSink> sink_watch = sink;

    {
        auto router = admin::AdminRouterBuilder::buildAdminRouter(
            svc, composition::shareRegistry(runtime), h.config.admin, sink);
        sink.reset();
        BOOST_TEST(!sink_watch.expired());

        const auto request = Harness::req(
            bhttp::verb::get, "/admin/api/v1/auth/me");
        const auto response = router.dispatch(
            request, h.config, false, std::nullopt);
        BOOST_TEST(response.result_int() == 401U);
        BOOST_TEST(auditCount(repository, "permission_denied") == 1U);
    }

    BOOST_TEST(sink_watch.expired());
}

BOOST_AUTO_TEST_CASE(router_co_owned_clock_drives_idle_expiry)
{
    Harness h;
    h.config.admin.session_idle_seconds = 60;
    auto svc = h.makeService();
    auto runtime = h.makeRuntime();
    auto clock = std::make_shared<ManualClock>(std::chrono::system_clock::now());
    const std::weak_ptr<ManualClock> clock_watch = clock;
    auto router = admin::AdminRouterBuilder::buildAdminRouter(
        svc, composition::shareRegistry(runtime), h.config.admin, nullptr, {}, clock);
    clock.reset();
    BOOST_TEST(!clock_watch.expired());

    const auto login_request = Harness::loginReq();
    const auto login = router.dispatch(
        login_request, h.config, false, std::nullopt);
    BOOST_TEST(login.result_int() == 200U);
    const std::string cookie = sessionCookiePair(login);
    BOOST_REQUIRE(cookie.rfind("admin_session=", 0) == 0);

    auto me_request = Harness::req(bhttp::verb::get, "/admin/api/v1/auth/me");
    me_request.set(bhttp::field::cookie, cookie);
    BOOST_TEST(router.dispatch(me_request, h.config, false, std::nullopt)
                   .result_int()
               == 200U);

    const auto retained_clock = clock_watch.lock();
    BOOST_REQUIRE(retained_clock != nullptr);
    retained_clock->advance(std::chrono::seconds(
        h.config.admin.session_idle_seconds + 30));
    BOOST_TEST(router.dispatch(me_request, h.config, false, std::nullopt)
                   .result_int()
               == 401U);
}
