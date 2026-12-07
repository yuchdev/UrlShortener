// tracking__02 - streaming request-body cap on the real HTTP session (Task 06.0
// subtask 03, G6 / threat model T-209).
//
// Type: integration (a real PlainSession over a loopback TCP socket, driven by
// HttpServer on its own io_context thread, with a live tracking ingest service
// so the /api/v1/tracking/ routes are registered and the session installs the
// tracking body_limit). Scenario: an oversize tracking POST (20 KB and 200 KB,
// with Content-Length and chunked/without Content-Length) is refused with 413
// while streaming - before the body is fully buffered and before the handler
// runs - and nothing is enqueued; a non-tracking body between the tracking cap
// (16 KB) and max_request_body_bytes (64 KB) is still accepted (not 413) while a
// body over 64 KB is still refused with the generic 413 exactly as before; two
// sequential requests are each served. Boundaries: the session reads the header
// first, chooses the cap by a cheap prefix test, then streams the body under the
// parser body_limit; the tracking 413 carries the handler's fixed
// "invalid tracking request" envelope, the generic 413 the "request body too
// large" one. On failure first check: http_session.cpp onReadHeader/onRead and
// chooseBodyLimit; whether global_tracking_ingest_service() is installed.

#define BOOST_TEST_MODULE tracking_body_limit_streaming
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include <url_shortener/core/config.hpp>
#include <url_shortener/http/http_server.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>

namespace net = boost::asio;
namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
using tcp = net::ip::tcp;
using namespace url_shortener;

namespace
{

/// @brief Parsed outcome of one client exchange.
struct Exchange
{
    ///< HTTP status code of the response, or 0 when no response parsed.
    int status = 0;

    ///< Response body (for asserting which 413 envelope was produced).
    std::string body;
};

/// @brief Sends @p raw_request verbatim and returns the parsed response.
///
/// The request bytes are written on a dedicated thread (and any write error is
/// ignored) because the server legitimately refuses an over-limit body and
/// closes the connection mid-upload; the response is read on the calling thread.
///
/// @param endpoint The server's loopback endpoint.
/// @param raw_request The exact request bytes to send (headers + body).
/// @return The parsed @ref Exchange (status 0 on a read failure before any
///         status line was parsed).
Exchange send_raw(const tcp::endpoint& endpoint, const std::string& raw_request)
{
    net::io_context ioc;
    tcp::socket sock {ioc};
    sock.connect(endpoint);

    std::thread writer(
        [&]
        {
            boost::system::error_code wec;
            net::write(sock, net::buffer(raw_request), wec);
            boost::system::error_code sec;
            sock.shutdown(tcp::socket::shutdown_send, sec);
        });

    Exchange out;
    beast::flat_buffer buffer;
    bhttp::response<bhttp::string_body> res;
    boost::system::error_code rec;
    bhttp::read(sock, buffer, res, rec);
    if (!rec || rec == bhttp::error::end_of_stream) {
        out.status = static_cast<int>(res.result_int());
        out.body = res.body();
    }

    if (writer.joinable()) {
        writer.join();
    }
    boost::system::error_code cec;
    sock.close(cec);
    return out;
}

/// @brief Builds a POST with an explicit Content-Length and a body of @p size
///        bytes of JSON-ish filler.
std::string content_length_post(const std::string& target, std::size_t size)
{
    std::string body = "{\"slug\":\"abc123\",\"provider\":\"thumbmark\",\"x\":\"";
    body.append(size, 'a');
    body += "\"}";
    std::string req = "POST " + target + " HTTP/1.1\r\n";
    req += "Host: 127.0.0.1\r\n";
    req += "Content-Type: application/json\r\n";
    req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    req += "Connection: close\r\n\r\n";
    req += body;
    return req;
}

/// @brief Builds a chunked POST (no Content-Length) whose single chunk carries
///        @p size bytes of filler.
std::string chunked_post(const std::string& target, std::size_t size)
{
    std::string body = "{\"slug\":\"abc123\",\"provider\":\"thumbmark\",\"x\":\"";
    body.append(size, 'a');
    body += "\"}";
    char hex[32];
    std::snprintf(hex, sizeof(hex), "%zx", body.size());
    std::string req = "POST " + target + " HTTP/1.1\r\n";
    req += "Host: 127.0.0.1\r\n";
    req += "Content-Type: application/json\r\n";
    req += "Transfer-Encoding: chunked\r\n";
    req += "Connection: close\r\n\r\n";
    req += std::string(hex) + "\r\n";
    req += body + "\r\n";
    req += "0\r\n\r\n";
    return req;
}

/// @brief Suite-wide server with a live tracking ingest service, started once so
///        the process-wide ingest service and the lazily-built public router
///        stay stable across every case (avoiding a dangling global).
struct ServerState
{
    net::io_context ioc;
    tracking::BoundedTrackingQueue queue {256};
    tracking::TrackingIngestService service {queue};
    std::unique_ptr<HttpServer> server;
    std::thread thread;
    tcp::endpoint endpoint;

    ServerState()
    {
        ServerConfig config;
        config.http_enabled = true;
        config.http_port = 0;  // OS-assigned ephemeral port
        config.http_bind_address = "127.0.0.1";
        config.tls.enabled = false;
        config.fingerprint.tracking_enabled = true;
        // Defaults: tracking cap 16 KB, max_request_body_bytes 64 KB.
        server = std::make_unique<HttpServer>(ioc, std::move(config), &service);
        server->run();
        endpoint = server->httpLocalEndpoint();
        thread = std::thread([this] { ioc.run(); });
    }

    ~ServerState()
    {
        // Join the I/O thread before touching the acceptor: HttpServer::stop()
        // is not thread-safe against a running accept loop (production calls
        // it on the I/O thread), and the thread sanitizer reports the race.
        ioc.stop();
        if (thread.joinable()) {
            thread.join();
        }
        server->stop();
        tracking::set_global_tracking_ingest_service(nullptr);
    }
};

ServerState* g_state = nullptr;

/// @brief Global fixture owning the single shared server for the module.
struct GlobalServerFixture
{
    ServerState state;
    GlobalServerFixture() { g_state = &state; }
    ~GlobalServerFixture() { g_state = nullptr; }
};

}  // namespace

BOOST_TEST_GLOBAL_FIXTURE(GlobalServerFixture);

// (a) Normal case: an oversize tracking POST is refused with 413 and nothing is
// enqueued, for 20 KB and 200 KB, both with Content-Length and chunked.
BOOST_AUTO_TEST_CASE(oversize_tracking_post_is_refused_413_and_not_enqueued)
{
    const std::string target = "/api/v1/tracking/fingerprint";

    const Exchange cl20 =
        send_raw(g_state->endpoint, content_length_post(target, 20 * 1024));
    BOOST_TEST(cl20.status == 413);
    BOOST_TEST(cl20.body.find("invalid tracking request") != std::string::npos);

    const Exchange cl200 =
        send_raw(g_state->endpoint, content_length_post(target, 200 * 1024));
    BOOST_TEST(cl200.status == 413);

    const Exchange ch20 =
        send_raw(g_state->endpoint, chunked_post(target, 20 * 1024));
    BOOST_TEST(ch20.status == 413);
    BOOST_TEST(ch20.body.find("invalid tracking request") != std::string::npos);

    const Exchange ch200 =
        send_raw(g_state->endpoint, chunked_post(target, 200 * 1024));
    BOOST_TEST(ch200.status == 413);

    // The session refused each body before the handler ran, so nothing reached
    // the queue or bumped the accepted/overflow counters.
    BOOST_TEST(g_state->queue.get_stats().depth == 0u);
    BOOST_TEST(g_state->queue.get_stats().enqueued_total == 0u);
    BOOST_TEST(g_state->service.metrics().accepted.load() == 0u);
}

// (b) A non-tracking body between the tracking cap (16 KB) and the request cap
// (64 KB) is accepted (not 413); a non-tracking body over 64 KB is still refused
// with the generic 413 envelope, exactly as before this change.
BOOST_AUTO_TEST_CASE(non_tracking_body_cap_is_unchanged)
{
    // 32 KB to the URI-store fallback: above the tracking cap but below the
    // request cap, so the session streams the whole body and dispatches (any
    // non-413 response proves acceptance).
    const Exchange accepted =
        send_raw(g_state->endpoint, content_length_post("/store-fallback-a",
                                                        32 * 1024));
    BOOST_TEST(accepted.status != 0);
    BOOST_TEST(accepted.status != 413);

    // 100 KB (> 64 KB, < Beast's old 1 MB default): refused with the generic
    // 413 payload_too_large, the same envelope the post-read check produced.
    const Exchange refused =
        send_raw(g_state->endpoint, content_length_post("/store-fallback-b",
                                                        100 * 1024));
    BOOST_TEST(refused.status == 413);
    BOOST_TEST(refused.body.find("payload_too_large") != std::string::npos);
    BOOST_TEST(refused.body.find("request body too large") != std::string::npos);
}

// (c) Keep-alive / sequential service: two sequential requests are each served
// (the session serves one request per connection, so this issues two
// connections and asserts both complete normally after the parser refactor).
BOOST_AUTO_TEST_CASE(sequential_requests_still_served)
{
    const std::string get =
        "GET /healthz HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";

    const Exchange first = send_raw(g_state->endpoint, get);
    BOOST_TEST(first.status == 200);

    const Exchange second = send_raw(g_state->endpoint, get);
    BOOST_TEST(second.status == 200);
}
