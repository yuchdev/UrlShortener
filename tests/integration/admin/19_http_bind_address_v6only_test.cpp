#define BOOST_TEST_MODULE http_bind_address_v6only_test
#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <thread>
#include <utility>

#include <boost/asio.hpp>

#include "url_shortener/core/config.hpp"
#include "url_shortener/http/http_server.hpp"

// Test type: integration (IPv6 bind + IPV6_V6ONLY on the public HttpServer).
// Scenario: a server started with an IPv6 --http-bind-address sets the public
// acceptor's v6_only option to true (Task 03.0 review leftover, item 9), so an
// all-IPv6 bind (`::`) binds exactly the IPv6 family and does NOT dual-stack to
// IPv4: an IPv6 loopback client is accepted while an IPv4 loopback client is
// refused. Skipped (warned) when the environment has no usable IPv6.
// On failure first check: the open/set-option/bind/listen acceptor setup in
// HttpServer::run (open_bound_acceptor) in src/http/http_server.cpp.

namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace url_shortener;

BOOST_AUTO_TEST_CASE(ipv6_bind_is_v6only_and_refuses_ipv4)
{
    net::io_context ioc;

    ServerConfig config;
    config.http_bind_address = "::";  // all IPv6 interfaces
    config.http_port = 0;  // OS-assigned ephemeral port
    config.http_enabled = true;
    config.tls.enabled = false;

    HttpServer server(ioc, std::move(config));
    try {
        server.run();
    }
    catch (const std::exception& e) {
        // No usable IPv6 in this environment: skip rather than fail.
        BOOST_WARN_MESSAGE(false,
                           std::string("IPv6 bind unavailable, skipping: ")
                               + e.what());
        return;
    }

    const tcp::endpoint bound = server.httpLocalEndpoint();
    BOOST_REQUIRE(bound.port() != 0);
    BOOST_TEST(bound.address().is_v6());

    std::thread io_thread([&ioc]() { ioc.run(); });

    // An IPv6 loopback client is accepted.
    {
        net::io_context client_ioc;
        tcp::socket socket(client_ioc);
        boost::system::error_code ec;
        socket.connect(
            tcp::endpoint(net::ip::make_address("::1"), bound.port()), ec);
        BOOST_TEST(!ec);  // accepted on IPv6 loopback
        socket.close();
    }

    // An IPv4 loopback client is REFUSED: the v6-only bind does not accept
    // mapped IPv4, so 127.0.0.1 on the same port is not listening.
    {
        net::io_context client_ioc;
        tcp::socket socket(client_ioc);
        boost::system::error_code ec;
        socket.connect(
            tcp::endpoint(net::ip::make_address("127.0.0.1"), bound.port()),
            ec);
        BOOST_TEST(static_cast<bool>(ec));  // refused: v6-only, not dual-stack
        socket.close();
    }

    server.stop();
    ioc.stop();
    io_thread.join();
}
