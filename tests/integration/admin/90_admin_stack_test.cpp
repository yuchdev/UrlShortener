#define BOOST_TEST_MODULE admin_stack_test
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <boost/asio.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/core/admin_stack.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/admin/service/admin_auth_store.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/sql/sql_admin_audit_repository.hpp"
#include "url_shortener/storage/sql/sql_identity_schema.hpp"

// Test type: integration (AdminStack over a real on-disk AdminAuthStore + a
// real loopback listener on its own thread).
// Scenario: the single-owner admin composition root (ARCHITECTURE.md "Admin
// listener ownership") builds the whole chain in dependency order and serves
// login, logout, and authenticated requests over TCP. It also covers throttle
// and Host/CSRF gates, store/session lifetime across stack teardown, concurrent
// clients, stack isolation, and listener lifecycle failures.
// On failure first check: AdminStack::create wiring and ~AdminStack in
// src/admin/admin_stack.cpp, then AdminHttpServer::run/stop.

namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace url_shortener;

namespace
{

std::string unique_dir()
{
    std::random_device device;
    const auto draw = (static_cast<unsigned long long>(device()) << 32U)
        ^ static_cast<unsigned long long>(device());
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "us_admin_stack_%llx", draw);
    return (std::filesystem::temp_directory_path() / buffer).string();
}

struct TempDir
{
    std::string path = unique_dir();
    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Reserves a currently free loopback port. The admin Host allowlist is built
// from `config.admin.port` at composition time, so the stack needs the concrete
// port up front (an OS-assigned `0` would never match the client's Host).
std::uint16_t freeLoopbackPort()
{
    net::io_context ioc;
    tcp::acceptor acceptor(ioc, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0));
    return acceptor.local_endpoint().port();
}

struct Fixture
{
    TempDir dir;
    ServerConfig config;
    app::LinkBackendHandle backend;
    std::shared_ptr<admin::AdminAuthStore> store;

    Fixture()
    {
        config.admin.enabled = true;
        config.admin.data_dir = dir.path;
        config.admin.csrf_key =
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        config.admin.bind_address = "127.0.0.1";
        config.admin.port = freeLoopbackPort();
        store = std::make_shared<admin::AdminAuthStore>(dir.path);
        storage::sql::SqlIdentitySchema::Bootstrap(store->session(),
                                                   /*is_postgres=*/false);
        UserCredentialsRepository users(store->session());
        PasswordHasher hasher;
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
    }
};

std::string http_roundtrip(std::uint16_t port, const std::string& request)
{
    net::io_context ioc;
    tcp::socket socket(ioc);
    socket.connect(tcp::endpoint(net::ip::make_address("127.0.0.1"), port));
    net::write(socket, net::buffer(request));
    std::string response;
    boost::system::error_code ec;
    char buf[4096];
    for (;;) {
        const std::size_t n = socket.read_some(net::buffer(buf), ec);
        response.append(buf, n);
        if (ec) {
            break;
        }
    }
    return response;
}

// Extracts `admin_session=<token>` from a raw response's Set-Cookie header.
std::string sessionCookiePair(const std::string& raw)
{
    static const std::string k_marker = "admin_session=";
    const std::size_t at = raw.find(k_marker);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t end = raw.find_first_of(";\r", at);
    return raw.substr(at, end - at);
}

std::string csrfFromBody(const std::string& raw)
{
    static const std::string k_marker = "\"csrf_token\":\"";
    const std::size_t body_at = raw.find("\r\n\r\n");
    if (body_at == std::string::npos) {
        return {};
    }
    const std::size_t at = raw.find(k_marker, body_at + 4);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t value_at = at + k_marker.size();
    const std::size_t end = raw.find('"', value_at);
    if (end == std::string::npos) {
        return {};
    }
    return raw.substr(value_at, end - value_at);
}

std::string login_request(const std::string& host)
{
    const std::string body = R"({"username":"admin","password":"secret"})";
    return "POST /admin/api/v1/auth/login HTTP/1.1\r\nHost: " + host
        + "\r\nContent-Type: application/json\r\nContent-Length: "
        + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n"
        + body;
}

std::string me_request(const std::string& host, const std::string& cookie)
{
    std::string request =
        "GET /admin/api/v1/auth/me HTTP/1.1\r\nHost: " + host + "\r\n";
    if (!cookie.empty()) {
        request += "Cookie: " + cookie + "\r\n";
    }
    return request + "Connection: close\r\n\r\n";
}

std::string logout_request(const std::string& host,
                          const std::string& cookie,
                          const std::string& csrf)
{
    return "POST /admin/api/v1/auth/logout HTTP/1.1\r\nHost: " + host
        + "\r\nCookie: " + cookie
        + "\r\nContent-Type: application/json\r\nX-CSRF-Token: " + csrf
        + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
}

std::string logout_request_without_csrf(const std::string& host,
                                        const std::string& cookie)
{
    return "POST /admin/api/v1/auth/logout HTTP/1.1\r\nHost: " + host
        + "\r\nCookie: " + cookie
        + "\r\nContent-Type: application/json\r\nContent-Length: 0"
          "\r\nConnection: close\r\n\r\n";
}

std::size_t auditCount(storage::IAdminAuditRepository& repository,
                       const std::string& action)
{
    storage::AdminAuditQuery query;
    query.action = action;
    storage::AdminAuditPage page;
    std::string error;
    BOOST_REQUIRE(repository.query(query, &page, &error));
    return page.total;
}

}  // namespace

BOOST_AUTO_TEST_CASE(create_rejects_null_store)
{
    ServerConfig config;
    app::LinkBackendHandle backend;
    BOOST_CHECK_THROW(admin::AdminStack::create(config, backend, nullptr),
                      std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(stack_serves_login_and_me_over_its_listener)
{
    Fixture f;
    std::unique_ptr<admin::AdminStack> stack =
        admin::AdminStack::create(f.config, f.backend, f.store);
    BOOST_TEST(stack->registry().find("auth.me") != nullptr);
    BOOST_TEST(stack->boundPort() == 0U);

    stack->run();
    const std::uint16_t port = stack->boundPort();
    BOOST_REQUIRE(port == f.config.admin.port);
    const std::string host = "127.0.0.1:" + std::to_string(port);

    const std::string body = R"({"username":"admin","password":"secret"})";
    const std::string login = http_roundtrip(
        port,
        "POST /admin/api/v1/auth/login HTTP/1.1\r\nHost: " + host
            + "\r\nContent-Type: application/json\r\nContent-Length: "
            + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n"
            + body);
    BOOST_TEST(login.rfind("HTTP/1.1 200", 0) == 0);
    const std::string cookie = sessionCookiePair(login);
    BOOST_REQUIRE(!cookie.empty());

    const std::string me = http_roundtrip(
        port,
        "GET /admin/api/v1/auth/me HTTP/1.1\r\nHost: " + host
            + "\r\nCookie: " + cookie + "\r\nConnection: close\r\n\r\n");
    BOOST_TEST(me.rfind("HTTP/1.1 200", 0) == 0);
    BOOST_TEST(me.find("\"username\":\"admin\"") != std::string::npos);

    stack->stop();
    stack->stop();  // idempotent
}

BOOST_AUTO_TEST_CASE(stack_tears_down_cleanly_in_every_order)
{
    Fixture f;
    // Never started.
    {
        auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    }
    // Started and destroyed WITHOUT an explicit stop: the destructor joins the
    // admin thread before any member it reaches is torn down.
    {
        auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
        stack->run();
        BOOST_REQUIRE(stack->boundPort() != 0);
    }
    // The caller's store handle is still valid after every stack is gone
    // (co-owned, never closed by the stack).
    BOOST_TEST(!f.store->path().empty());
    UserCredentialsRepository users(f.store->session());
    BOOST_TEST(users.findByUsername("admin").has_value());
}

BOOST_AUTO_TEST_CASE(stack_uses_injected_clock)
{
    Fixture f;
    admin::AdminStackOptions options;
    auto clock = std::make_shared<ManualClock>(std::chrono::system_clock::now());
    options.clock = clock;
    const std::weak_ptr<ManualClock> watch = clock;
    auto stack = admin::AdminStack::create(
        f.config, f.backend, f.store, std::move(options));
    clock.reset();
    options.clock.reset();
    // The stack co-owns the injected clock for its whole lifetime.
    BOOST_TEST(!watch.expired());
    stack.reset();
    BOOST_TEST(watch.expired());
}

BOOST_AUTO_TEST_CASE(stack_audits_denies_into_its_repository)
{
    Fixture f;
    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    stack->run();
    const std::uint16_t port = stack->boundPort();
    BOOST_REQUIRE(port != 0U);
    const std::string host = "127.0.0.1:" + std::to_string(port);

    const std::string me = http_roundtrip(port, me_request(host, {}));
    BOOST_TEST(me.rfind("HTTP/1.1 401", 0) == 0);
    BOOST_TEST(auditCount(stack->auditRepository(), "permission_denied") == 1U);
    BOOST_TEST(stack->auditSink().failure_count() == 0U);
}

BOOST_AUTO_TEST_CASE(stack_injected_clock_drives_session_idle_expiry)
{
    Fixture f;
    f.config.admin.session_idle_seconds = 60;
    auto clock = std::make_shared<ManualClock>(std::chrono::system_clock::now());
    admin::AdminStackOptions options;
    options.clock = clock;
    auto stack = admin::AdminStack::create(
        f.config, f.backend, f.store, std::move(options));
    stack->run();
    const std::uint16_t port = stack->boundPort();
    BOOST_REQUIRE(port != 0U);
    const std::string host = "127.0.0.1:" + std::to_string(port);

    const std::string login = http_roundtrip(port, login_request(host));
    BOOST_TEST(login.rfind("HTTP/1.1 200", 0) == 0);
    const std::string cookie = sessionCookiePair(login);
    BOOST_REQUIRE(!cookie.empty());
    BOOST_TEST(http_roundtrip(port, me_request(host, cookie))
                   .rfind("HTTP/1.1 200", 0)
               == 0);

    clock->advance(std::chrono::seconds(f.config.admin.session_idle_seconds + 30));
    BOOST_TEST(http_roundtrip(port, me_request(host, cookie))
                   .rfind("HTTP/1.1 401", 0)
               == 0);
}

BOOST_AUTO_TEST_CASE(run_on_occupied_port_throws_and_stack_destroys_cleanly)
{
    Fixture f;
    net::io_context ioc;
    tcp::acceptor blocker(ioc);
    const tcp::endpoint endpoint(net::ip::make_address("127.0.0.1"),
                                 f.config.admin.port);
    blocker.open(endpoint.protocol());
    blocker.bind(endpoint);
    blocker.listen();

    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    BOOST_CHECK_THROW(stack->run(), std::runtime_error);
    BOOST_TEST(stack->boundPort() == 0U);
    BOOST_CHECK_NO_THROW(stack->stop());
    BOOST_CHECK_NO_THROW(stack.reset());
}

BOOST_AUTO_TEST_CASE(stack_accessors_expose_one_consistent_graph)
{
    Fixture f;
    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    BOOST_TEST(stack->registry().find("auth.me") != nullptr);

    const admin::LoginOutcome login =
        stack->authService().login("127.0.0.1", "admin", "secret");
    BOOST_REQUIRE(login.ok);
    BOOST_TEST(stack->authService().introspect(login.raw_token).active);
    stack->authService().logout(login.raw_token, "127.0.0.1", "admin");
    BOOST_TEST(!stack->authService().introspect(login.raw_token).active);

    BOOST_TEST(auditCount(stack->auditRepository(), "logout") == 1U);
    BOOST_TEST(stack->auditSink().failure_count() == 0U);
}

BOOST_AUTO_TEST_CASE(logout_over_tcp_revokes_session_and_is_audited)
{
    Fixture f;
    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    stack->run();
    const std::uint16_t port = stack->boundPort();
    const std::string host = "127.0.0.1:" + std::to_string(port);

    const std::string login = http_roundtrip(port, login_request(host));
    BOOST_TEST(login.rfind("HTTP/1.1 200", 0) == 0);
    const std::string cookie = sessionCookiePair(login);
    const std::string csrf = csrfFromBody(login);
    BOOST_REQUIRE(!cookie.empty());
    BOOST_REQUIRE(!csrf.empty());

    const std::string logout = http_roundtrip(
        port, logout_request(host, cookie, csrf));
    BOOST_TEST(logout.rfind("HTTP/1.1 204", 0) == 0);
    BOOST_TEST(http_roundtrip(port, me_request(host, cookie))
                   .rfind("HTTP/1.1 401", 0)
               == 0);
    BOOST_TEST(auditCount(stack->auditRepository(), "logout") == 1U);
}

BOOST_AUTO_TEST_CASE(logout_without_csrf_is_refused_and_session_survives)
{
    Fixture f;
    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    stack->run();
    const std::uint16_t port = stack->boundPort();
    const std::string host = "127.0.0.1:" + std::to_string(port);

    const std::string login = http_roundtrip(port, login_request(host));
    BOOST_TEST(login.rfind("HTTP/1.1 200", 0) == 0);
    const std::string cookie = sessionCookiePair(login);
    BOOST_REQUIRE(!cookie.empty());

    const std::string logout = http_roundtrip(
        port, logout_request_without_csrf(host, cookie));
    BOOST_TEST(logout.rfind("HTTP/1.1 403", 0) == 0);
    BOOST_TEST(http_roundtrip(port, me_request(host, cookie))
                   .rfind("HTTP/1.1 200", 0)
               == 0);
}

BOOST_AUTO_TEST_CASE(login_throttle_applies_over_tcp)
{
    Fixture f;
    f.config.admin.login_rate_limit = 2;
    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    stack->run();
    const std::uint16_t port = stack->boundPort();
    const std::string host = "127.0.0.1:" + std::to_string(port);

    BOOST_TEST(http_roundtrip(port, login_request(host))
                   .rfind("HTTP/1.1 200", 0)
               == 0);
    BOOST_TEST(http_roundtrip(port, login_request(host))
                   .rfind("HTTP/1.1 200", 0)
               == 0);
    const std::string throttled = http_roundtrip(port, login_request(host));
    BOOST_TEST(throttled.rfind("HTTP/1.1 429", 0) == 0);
}

BOOST_AUTO_TEST_CASE(foreign_host_login_is_refused_over_tcp)
{
    Fixture f;
    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    stack->run();
    const std::uint16_t port = stack->boundPort();

    const std::string response = http_roundtrip(
        port, login_request("attacker.example:" + std::to_string(port)));
    BOOST_TEST(response.rfind("HTTP/1.1 401", 0) == 0);
    BOOST_TEST(response.find("Set-Cookie:") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(stack_co_owns_store_after_caller_drops_it)
{
    Fixture f;
    std::weak_ptr<admin::AdminAuthStore> store_watch = f.store;
    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    f.store.reset();
    BOOST_TEST(!store_watch.expired());

    stack->run();
    const std::uint16_t port = stack->boundPort();
    const std::string host = "127.0.0.1:" + std::to_string(port);
    BOOST_TEST(http_roundtrip(port, login_request(host))
                   .rfind("HTTP/1.1 200", 0)
               == 0);

    stack.reset();
    BOOST_TEST(store_watch.expired());
}

BOOST_AUTO_TEST_CASE(session_survives_stack_rebuild_over_same_store)
{
    Fixture f;
    const std::uint16_t port = f.config.admin.port;
    const std::string host = "127.0.0.1:" + std::to_string(port);
    std::string cookie;
    {
        auto first = admin::AdminStack::create(f.config, f.backend, f.store);
        first->run();
        const std::string login = http_roundtrip(port, login_request(host));
        BOOST_TEST(login.rfind("HTTP/1.1 200", 0) == 0);
        cookie = sessionCookiePair(login);
        BOOST_REQUIRE(!cookie.empty());
        first->stop();
    }

    auto second = admin::AdminStack::create(f.config, f.backend, f.store);
    second->run();
    BOOST_TEST(second->boundPort() == port);
    BOOST_TEST(http_roundtrip(port, me_request(host, cookie))
                   .rfind("HTTP/1.1 200", 0)
               == 0);
}

BOOST_AUTO_TEST_CASE(concurrent_clients_share_one_session_safely)
{
    Fixture f;
    auto stack = admin::AdminStack::create(f.config, f.backend, f.store);
    stack->run();
    const std::uint16_t port = stack->boundPort();
    const std::string host = "127.0.0.1:" + std::to_string(port);
    const std::string login = http_roundtrip(port, login_request(host));
    BOOST_REQUIRE(login.rfind("HTTP/1.1 200", 0) == 0);
    const std::string cookie = sessionCookiePair(login);
    BOOST_REQUIRE(!cookie.empty());

    constexpr std::size_t k_clients = 8;
    std::vector<std::string> responses(k_clients);
    std::vector<std::thread> clients;
    clients.reserve(k_clients);
    for (std::size_t i = 0; i < k_clients; ++i) {
        clients.emplace_back([&, i]
        {
            responses[i] = http_roundtrip(port, me_request(host, cookie));
        });
    }
    for (std::thread& client : clients) {
        client.join();
    }
    for (const std::string& response : responses) {
        BOOST_TEST(response.rfind("HTTP/1.1 200", 0) == 0);
    }
}

BOOST_AUTO_TEST_CASE(two_stacks_are_isolated)
{
    Fixture first_fixture;
    auto first = admin::AdminStack::create(
        first_fixture.config, first_fixture.backend, first_fixture.store);
    first->run();
    const std::uint16_t first_port = first->boundPort();
    const std::string first_host =
        "127.0.0.1:" + std::to_string(first_port);
    const std::string login =
        http_roundtrip(first_port, login_request(first_host));
    BOOST_REQUIRE(login.rfind("HTTP/1.1 200", 0) == 0);
    const std::string cookie = sessionCookiePair(login);
    BOOST_REQUIRE(!cookie.empty());

    // Constructing the second fixture while the first listener is bound
    // ensures its free-port probe cannot select the first listener's port.
    Fixture second_fixture;
    auto second = admin::AdminStack::create(
        second_fixture.config, second_fixture.backend, second_fixture.store);
    second->run();
    const std::uint16_t second_port = second->boundPort();
    BOOST_REQUIRE(second_port != first_port);
    const std::string second_host =
        "127.0.0.1:" + std::to_string(second_port);

    BOOST_TEST(http_roundtrip(second_port, me_request(second_host, cookie))
                   .rfind("HTTP/1.1 401", 0)
               == 0);
}
