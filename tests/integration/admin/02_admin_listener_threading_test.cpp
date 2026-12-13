#define BOOST_TEST_MODULE admin_listener_threading_test
#include <chrono>
#include <optional>
#include <string>

#include <boost/asio.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/admin_http_server.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"

// Test type: integration (real loopback socket + dedicated admin thread).
// Scenario: AdminHttpServer serves on its OWN io_context/thread (fix 3/IMPL-3)
// and applies the request-hardening caps on its acceptor (R12/T-140); clean
// shutdown joins the thread.
// On failure first check: AdminHttpServer::run/stop threading and the
// target/body caps in AdminPlainSession::onRead.

namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace url_shortener;

namespace
{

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

struct Stack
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

    Stack()
    {
        createSchema(db);
        config.admin.csrf_key =
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        config.admin.bind_address = "127.0.0.1";
        config.admin.port = 0;  // OS-assigned ephemeral port
        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
    }

    admin::AdminRouter makeRouter()
    {
        return admin::AdminRouterBuilder::buildAdminRouter(
            svc, composition::shareRegistry(runtime), config.admin);
    }
};

// Minimal synchronous HTTP/1.1 round-trip over a fresh TCP connection; returns
// the full raw response text (headers + body).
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

}  // namespace

BOOST_AUTO_TEST_CASE(admin_server_runs_on_its_own_thread_and_shuts_down_clean)
{
    Stack s;
    AdminHttpServer server(s.config, s.makeRouter());
    server.run();
    const std::uint16_t port = server.boundPort();
    BOOST_REQUIRE(port != 0);

    // The server services the request on its dedicated thread while this (main)
    // thread drives the client; anonymous /auth/me -> 401.
    const std::string resp = http_roundtrip(
        port,
        "GET /admin/api/v1/auth/me HTTP/1.1\r\nHost: 127.0.0.1:"
            + std::to_string(port) + "\r\nConnection: close\r\n\r\n");
    BOOST_TEST(resp.find("401") != std::string::npos);

    // Clean shutdown joins the admin thread (no hang).
    server.stop();
    BOOST_TEST(true);
}

BOOST_AUTO_TEST_CASE(admin_acceptor_enforces_target_cap)
{
    Stack s;
    s.config.max_request_target_length = 16;  // small target cap only
    AdminHttpServer server(s.config, s.makeRouter());
    server.run();
    const std::uint16_t port = server.boundPort();
    BOOST_REQUIRE(port != 0);

    const std::string long_target =
        "/admin/api/v1/auth/" + std::string(40, 'a');
    const std::string r414 = http_roundtrip(
        port,
        "GET " + long_target + " HTTP/1.1\r\nHost: 127.0.0.1:"
            + std::to_string(port) + "\r\nConnection: close\r\n\r\n");
    BOOST_TEST(r414.find("414") != std::string::npos);
    server.stop();
}

BOOST_AUTO_TEST_CASE(admin_acceptor_enforces_body_cap)
{
    Stack s;
    s.config.max_request_body_bytes = 16;  // small body cap; target cap default
    AdminHttpServer server(s.config, s.makeRouter());
    server.run();
    const std::uint16_t port = server.boundPort();
    BOOST_REQUIRE(port != 0);

    const std::string body(64, 'x');
    const std::string r413 = http_roundtrip(
        port,
        "POST /admin/api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1:"
            + std::to_string(port)
            + "\r\nContent-Type: application/json\r\nContent-Length: "
            + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n"
            + body);
    BOOST_TEST(r413.find("413") != std::string::npos);
    server.stop();
}
