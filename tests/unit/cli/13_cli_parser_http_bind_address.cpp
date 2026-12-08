/**
 * @file 13_cli_parser_http_bind_address.cpp
 * @brief Unit tests: the `--http-bind-address` flag for the public HTTP/HTTPS
 * listeners parses IPv4/IPv6 literals, rejects hostnames/garbage, and keeps the
 * historical `0.0.0.0` default when unset (security review T-156).
 *
 * Milestone 0002, Task 03.0 (review item 7).
 */
#define BOOST_TEST_MODULE CliParserHttpBindAddress
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <url_shortener/cli/cli_parser.hpp>

namespace
{
/// Build a mutable argv from string literals for CliParser::parse().
class ArgvBuilder
{
public:
    explicit ArgvBuilder(std::vector<std::string> args)
        : m_storage_(std::move(args))
    {
        m_pointers_.reserve(m_storage_.size());
        for (auto& arg : m_storage_) {
            m_pointers_.push_back(arg.data());
        }
    }

    int argc() const { return static_cast<int>(m_pointers_.size()); }

    char** argv() { return m_pointers_.data(); }

private:
    std::vector<std::string> m_storage_;
    std::vector<char*> m_pointers_;
};

/// Parse a server-mode invocation and return the resulting config.
ServerConfig parseConfig(std::vector<std::string> args)
{
    ArgvBuilder argv(std::move(args));
    return CliParser {}.parse(argv.argc(), argv.argv()).config;
}
}  // namespace

/**
 * [Unit][CLI] Default is the historical `0.0.0.0` (all interfaces) so existing
 * deployments bind exactly as before when the flag is absent.
 */
BOOST_AUTO_TEST_CASE(default_is_all_interfaces)
{
    const ServerConfig cfg = parseConfig({"url_shortener"});
    BOOST_CHECK_EQUAL(cfg.http_bind_address, std::string("0.0.0.0"));
}

/**
 * [Unit][CLI] IPv4 literals (loopback, a specific interface, all-interfaces)
 * are accepted and stored verbatim.
 */
BOOST_AUTO_TEST_CASE(accepts_ipv4_literals)
{
    BOOST_CHECK_EQUAL(
        parseConfig({"url_shortener", "--http-bind-address", "127.0.0.1"})
            .http_bind_address,
        std::string("127.0.0.1"));
    BOOST_CHECK_EQUAL(
        parseConfig({"url_shortener", "--http-bind-address", "192.168.1.10"})
            .http_bind_address,
        std::string("192.168.1.10"));
    BOOST_CHECK_EQUAL(
        parseConfig({"url_shortener", "--http-bind-address", "0.0.0.0"})
            .http_bind_address,
        std::string("0.0.0.0"));
}

/**
 * [Unit][CLI] IPv6 literals (loopback and all-interfaces) are accepted.
 */
BOOST_AUTO_TEST_CASE(accepts_ipv6_literals)
{
    BOOST_CHECK_EQUAL(
        parseConfig({"url_shortener", "--http-bind-address", "::1"})
            .http_bind_address,
        std::string("::1"));
    BOOST_CHECK_EQUAL(
        parseConfig({"url_shortener", "--http-bind-address", "::"})
            .http_bind_address,
        std::string("::"));
}

/**
 * [Unit][CLI] A hostname or garbage value is rejected (no DNS resolution): the
 * public listener must only ever bind a concrete IP literal.
 *
 * If this breaks, first check:
 *   - isValidIpLiteral uses boost::asio::ip::make_address (no name lookup).
 *   - The validation runs unconditionally against cfg.http_bind_address.
 */
BOOST_AUTO_TEST_CASE(rejects_hostnames_and_garbage)
{
    BOOST_CHECK_THROW(
        parseConfig({"url_shortener", "--http-bind-address", "localhost"}),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        parseConfig({"url_shortener", "--http-bind-address", "example.com"}),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        parseConfig({"url_shortener", "--http-bind-address", "not-an-ip"}),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        parseConfig(
            {"url_shortener", "--http-bind-address", "999.999.999.999"}),
        std::invalid_argument);
    BOOST_CHECK_THROW(parseConfig({"url_shortener", "--http-bind-address", ""}),
                      std::invalid_argument);
}
