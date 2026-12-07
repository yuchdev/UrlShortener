#define BOOST_TEST_MODULE http_bind_address_loopback_test
#include <cstdint>
#include <thread>
#include <utility>

#include <boost/asio.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/core/config.hpp"
#include "url_shortener/http/http_server.hpp"

// Test type: integration (real loopback acceptor over the public HttpServer).
// Scenario: a server started with --http-bind-address 127.0.0.1 binds its
// public plain-HTTP acceptor to a loopback address and accepts a loopback TCP
// connection (security review T-156, item 7). The acceptor's own local endpoint
// is inspected (not other interfaces) to confirm the bound address is loopback.
// The default (0.0.0.0) is covered by the CLI parser unit test; here we assert
// the non-default loopback bind actually takes effect at the socket layer.
// On failure first check: the bind_address resolution in HttpServer::run and
// ServerConfig::http_bind_address threading in src/http/http_server.cpp.

namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace url_shortener;

BOOST_AUTO_TEST_CASE(
    loopback_bind_accepts_on_loopback_and_binds_loopback_address)
{
    net::io_context ioc;

    ServerConfig config;
    config.http_bind_address = "127.0.0.1";
    config.http_port =
        0;  // OS-assigned ephemeral port (no fixed-port flakiness)
    config.http_enabled = true;
    config.tls.enabled = false;

    HttpServer server(ioc, std::move(config));
    server.run();

    // Inspect the acceptor's own endpoint: the bound address must be loopback
    // and a real port must have been assigned.
    const tcp::endpoint bound = server.httpLocalEndpoint();
    BOOST_REQUIRE(bound.port() != 0);
    BOOST_TEST(bound.address().is_loopback());

    std::thread io_thread([&ioc]() { ioc.run(); });

    // A loopback client connects to the bound port: the connection is accepted.
    {
        net::io_context client_ioc;
        tcp::socket socket(client_ioc);
        boost::system::error_code ec;
        socket.connect(
            tcp::endpoint(net::ip::make_address("127.0.0.1"), bound.port()),
            ec);
        BOOST_TEST(!ec);  // accepted on loopback
        socket.close();
    }

    ioc.stop();
    io_thread.join();
    server.stop();
}
