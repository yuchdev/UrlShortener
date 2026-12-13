#define BOOST_TEST_MODULE admin_db_lock_contained_test
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>

#include <boost/test/unit_test.hpp>

#if defined(__unix__) || defined(__APPLE__)
#    include <unistd.h>
#endif

#include <boost/asio.hpp>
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

// Test type: integration (real loopback admin listener on its own thread + a
// real file-backed SQLite admin store with a short busy_timeout, and a SECOND
// connection that holds a write lock).
//
// Scenario (close-review H1): a `database is locked` (SOCI throw) on the admin
// login / session-validation / audit-append path must be CONTAINED by the admin
// request dispatch boundary, never abort the process. With a second connection
// holding a RESERVED write lock, the admin store's writes time out and SOCI
// throws; the boundary must turn that into a fixed, value-free `503` that leaks
// no DB path / exception text, the admin thread must survive, session
// validation must FAIL CLOSED (not authenticated / 503, never authenticated),
// and once the lock is released the very next login must succeed on the same
// live server.
//
// Boundaries: unlocked (200) vs. locked (503); login (write) vs. session
// validation (write); lock held vs. released. On failure first check the
// try/catch around router_.dispatch and the resilient run loop in
// src/http/admin_http_server.cpp (AdminPlainSession::onRead / run()).
//
// A second case (K) covers admin request hardening: an over-cap body to the
// pre-auth login route is refused 413 at read time by the parser body_limit set
// in AdminPlainSession::run(), never fully buffered.

namespace net = boost::asio;
using tcp = net::ip::tcp;
namespace fs = std::filesystem;
using namespace url_shortener;

namespace
{

// Reserves an ephemeral loopback port, reads its number, then releases it when
// `acc` (and its io_context) go out of scope at return; the caller rebinds that
// same port on the AdminHttpServer moments later.
//
// Port-reuse race (earlier review item): there IS a window between this
// acceptor closing and the server rebinding the number in which another process
// could grab the freed port (and, on the same host, a lingering TIME_WAIT
// socket could make the rebind fail without SO_REUSEADDR). This is accepted
// ONLY because the test binds loopback on a developer/CI host moments later; it
// must not be copied into production port selection, where a kernel-assigned
// port (bind to 0) held open for the socket's whole lifetime is the correct
// pattern. Using a concrete known port here is a deliberate trade so the Host
// allowlist
// (`127.0.0.1:<port>`) and the bound socket agree.
std::uint16_t free_loopback_port()
{
    net::io_context ioc;
    tcp::acceptor acc(ioc,
                      tcp::endpoint(net::ip::make_address("127.0.0.1"), 0));
    return acc.local_endpoint().port();
}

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

// The full auth stack + admin router over a FILE-backed SQLite session with a
// short busy_timeout, so a competing write lock makes the store throw quickly.
struct Stack
{
    std::string db_file;
    soci::session db;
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

    explicit Stack(const std::string& file)
        : db_file(file)
        , db(soci::sqlite3, file)
    {
        // A short busy_timeout so a locked write fails fast with SQLITE_BUSY
        // (SOCI throws) instead of waiting the production 5s.
        db << "PRAGMA busy_timeout = 300";
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        config.admin.csrf_key =
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        config.admin.bind_address = "127.0.0.1";
        // A concrete loopback port (not 0) so the Host allowlist
        // (`127.0.0.1:<port>`), the request Host header, and the bound socket
        // all agree — a successful authenticated round-trip over the real
        // listener needs the Host to be admitted (DNS-rebinding gate, R3).
        config.admin.port = free_loopback_port();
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

// One synchronous HTTP/1.1 round-trip over a fresh TCP connection; returns the
// full raw response text (status line + headers + body).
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

int status_of(const std::string& raw)
{
    // "HTTP/1.1 <code> <reason>"
    const auto sp = raw.find(' ');
    if (sp == std::string::npos || sp + 4 > raw.size()) {
        return -1;
    }
    return std::stoi(raw.substr(sp + 1, 3));
}

std::string cookie_token(const std::string& raw)
{
    const std::string key = "admin_session=";
    const auto pos = raw.find(key);
    if (pos == std::string::npos) {
        return {};
    }
    const auto start = pos + key.size();
    const auto end = raw.find_first_of(";\r\n", start);
    return raw.substr(start, end - start);
}

std::string login_request(std::uint16_t port)
{
    const std::string body = "{\"username\":\"admin\",\"password\":\"secret\"}";
    return "POST /admin/api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1:"
        + std::to_string(port)
        + "\r\nContent-Type: application/json\r\nContent-Length: "
        + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

// A login POST declaring a Content-Length well over the admin body cap (default
// 65536) but sending NO body: the read-time parser body_limit must refuse it at
// header completion with 413, WITHOUT waiting for or buffering the declared
// body. (If the listener buffered the whole body first, it would block waiting
// for the 70000 undelivered octets and hit the request deadline instead.)
std::string oversized_login_headers(std::uint16_t port)
{
    return "POST /admin/api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1:"
        + std::to_string(port)
        + "\r\nContent-Type: application/json\r\nContent-Length: 70000"
          "\r\nConnection: close\r\n\r\n";
}

}  // namespace

BOOST_AUTO_TEST_CASE(admin_db_lock_is_contained_as_503_and_server_survives)
{
    const fs::path dir = fs::temp_directory_path()
        / fs::path("urlshortener_admin30_"
#if defined(__unix__) || defined(__APPLE__)
                   + std::to_string(::getpid())
#endif
        );
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string db_file = (dir / "admin_auth.db").string();

    Stack s(db_file);
    AdminHttpServer server(s.config, s.makeRouter());
    server.run();
    const std::uint16_t port = server.boundPort();
    BOOST_REQUIRE(port != 0);

    // 1. Baseline: with no lock held, a login succeeds (200) and yields a
    // token.
    const std::string ok_raw = http_roundtrip(port, login_request(port));
    BOOST_TEST(status_of(ok_raw) == 200);
    const std::string token = cookie_token(ok_raw);
    BOOST_REQUIRE(!token.empty());

    // 2. Take and HOLD a RESERVED write lock from a second connection so the
    //    admin store's writes time out (SQLITE_BUSY -> SOCI throw).
    soci::session lock_conn(soci::sqlite3, db_file);
    lock_conn << "BEGIN IMMEDIATE";
    lock_conn << "INSERT INTO auth_audit_log(id, action, result, created_at) "
                 "VALUES('lock-holder', 'lock', 'lock', 0)";

    // 3. Login under the lock: the write throws deep in the broker and must be
    //    contained as a value-free 503 (generic failure that reveals nothing
    //    about the credentials), not a crash and not a 200.
    const std::string locked_login = http_roundtrip(port, login_request(port));
    BOOST_TEST(status_of(locked_login) == 503);
    // No exception text / DB path / lock wording leaks into the response.
    BOOST_TEST(locked_login.find("database") == std::string::npos);
    BOOST_TEST(locked_login.find("locked") == std::string::npos);
    BOOST_TEST(locked_login.find("sqlite") == std::string::npos);
    BOOST_TEST(locked_login.find(db_file) == std::string::npos);
    BOOST_TEST(locked_login.find(dir.string()) == std::string::npos);
    // The contained 503 is built in the dispatch exception boundary, OUTSIDE
    // AdminRouter::dispatch, so it must still carry the base admin security
    // headers every other admin response gets (close-review R2-N1): the catch
    // path runs decorateAdminApiResponse before replying.
    BOOST_TEST(locked_login.find("X-Content-Type-Options: nosniff")
               != std::string::npos);

    // 4. Session validation under the lock FAILS CLOSED: an authenticated /me
    //    (the validation path does a write) is contained as 503 — never a
    //    200/authenticated response.
    const std::string me =
        "GET /admin/api/v1/auth/me HTTP/1.1\r\nHost: "
        "127.0.0.1:"
        + std::to_string(port) + "\r\nCookie: admin_session=" + token
        + "\r\nConnection: close\r\n\r\n";
    const std::string locked_me = http_roundtrip(port, me);
    BOOST_TEST(status_of(locked_me) == 503);
    BOOST_TEST(locked_me.find("\"username\"") == std::string::npos);

    // 5. Release the lock; the SAME live server must now serve the next login
    //    successfully — proving the admin thread survived every contained
    //    throw.
    lock_conn << "ROLLBACK";
    const std::string recovered = http_roundtrip(port, login_request(port));
    BOOST_TEST(status_of(recovered) == 200);
    BOOST_TEST(!cookie_token(recovered).empty());

    server.stop();
    fs::remove_all(dir);
}

// Request-hardening (K): an over-cap request body to the pre-authentication
// login route is refused with 413 at read time (parser body_limit), not read
// whole and only then rejected. Declaring Content-Length over the cap while
// sending no body proves the refusal happens at header completion without the
// process buffering the declared payload.
BOOST_AUTO_TEST_CASE(oversized_login_body_is_refused_while_reading)
{
    const fs::path dir = fs::temp_directory_path()
        / fs::path("urlshortener_admin30b_"
#if defined(__unix__) || defined(__APPLE__)
                   + std::to_string(::getpid())
#endif
        );
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string db_file = (dir / "admin_auth.db").string();

    Stack s(db_file);
    AdminHttpServer server(s.config, s.makeRouter());
    server.run();
    const std::uint16_t port = server.boundPort();
    BOOST_REQUIRE(port != 0);

    const std::string raw = http_roundtrip(port, oversized_login_headers(port));
    BOOST_TEST(status_of(raw) == 413);
    // No session cookie is set and no exception/DB text leaks.
    BOOST_TEST(raw.find("admin_session=") == std::string::npos);
    // The 413 carries the base admin security headers (built outside dispatch).
    BOOST_TEST(raw.find("X-Content-Type-Options: nosniff")
               != std::string::npos);

    server.stop();
    fs::remove_all(dir);
}
