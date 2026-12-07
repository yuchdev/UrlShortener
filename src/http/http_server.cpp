#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>

#include <boost/asio/ip/v6_only.hpp>
#include <boost/asio/socket_base.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast.hpp>
#include <url_shortener/core/config.hpp>
#include <url_shortener/core/utils.hpp>
#include <url_shortener/http/http_server.hpp>
#include <url_shortener/http/http_session.hpp>
#include <url_shortener/http/request_handlers.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>

namespace beast = boost::beast;
namespace http = beast::http;
namespace net = boost::asio;
using tcp = net::ip::tcp;
namespace ssl = net::ssl;

namespace url_shortener
{

TlsConfig::ClientAuthMode parseClientAuthMode(const std::string& value)
{
    if (value == "optional") {
        return TlsConfig::ClientAuthMode::optional;
    }
    if (value == "required") {
        return TlsConfig::ClientAuthMode::required;
    }
    return TlsConfig::ClientAuthMode::none;
}

HttpServer::HttpServer(net::io_context& io_context,
                       ServerConfig config,
                       tracking::TrackingIngestService* tracking_service)
    : io_context_(io_context)
    , config_(std::move(config))
{
    config_.shortener_base_domain =
        normalizeAndValidateBaseDomain(config_.shortener_base_domain);
    // Publish the public tracking ingest front end (null when tracking is off)
    // before any request-serving thread exists, so the lazily-built public
    // router registers the tracking routes exactly when the write pipeline was
    // constructed (one composition root; Task 06.0 subtask 06 req 2).
    tracking::set_global_tracking_ingest_service(tracking_service);
}

boost::asio::ssl::context HttpServer::buildTlsContext() const
{
    ssl::context context {ssl::context::tls_server};
    context.set_options(ssl::context::default_workarounds
                        | ssl::context::no_sslv2 | ssl::context::no_sslv3
                        | ssl::context::no_tlsv1 | ssl::context::no_tlsv1_1
                        | ssl::context::single_dh_use);

    if (config_.tls.certificate_chain_file.empty()
        || config_.tls.private_key_file.empty())
    {
        throw std::runtime_error(
            "TLS enabled but certificate or key file is missing");
    }

    validatePrivateKeyFilePermissions(config_.tls.private_key_file);

    if (config_.tls.private_key_passphrase.has_value()) {
        context.set_password_callback(
            [this](std::size_t, ssl::context::password_purpose)
            { return *config_.tls.private_key_passphrase; });
    }

    configureTlsVersion(context, config_.tls.min_version);

    if (SSL_CTX_set_ciphersuites(context.native_handle(),
                                 config_.tls.cipher_suites.c_str())
        != 1)
    {
        throw std::runtime_error("Failed to set TLS 1.3 cipher suites");
    }

    if (SSL_CTX_set_cipher_list(context.native_handle(),
                                config_.tls.ciphers.c_str())
        != 1)
    {
        throw std::runtime_error("Failed to set TLS 1.2 cipher list");
    }

    SSL_CTX_set1_groups_list(context.native_handle(),
                             config_.tls.curves.c_str());

    if (!config_.tls.session_tickets) {
        SSL_CTX_set_options(context.native_handle(), SSL_OP_NO_TICKET);
    }

    if (config_.tls.session_cache) {
        SSL_CTX_set_session_cache_mode(context.native_handle(),
                                       SSL_SESS_CACHE_SERVER);
    }
    else {
        SSL_CTX_set_session_cache_mode(context.native_handle(),
                                       SSL_SESS_CACHE_OFF);
    }

    context.use_certificate_chain_file(config_.tls.certificate_chain_file);
    context.use_private_key_file(config_.tls.private_key_file,
                                 ssl::context::pem);
    if (!SSL_CTX_check_private_key(context.native_handle())) {
        throw std::runtime_error("Certificate and private key do not match");
    }

    if (config_.tls.ca_file.has_value()) {
        context.load_verify_file(*config_.tls.ca_file);
    }
    if (config_.tls.ca_path.has_value()) {
        SSL_CTX_load_verify_locations(
            context.native_handle(), nullptr, config_.tls.ca_path->c_str());
    }

    switch (config_.tls.client_auth_mode) {
        case TlsConfig::ClientAuthMode::none:
            context.set_verify_mode(ssl::verify_none);
            break;
        case TlsConfig::ClientAuthMode::optional:
            context.set_verify_mode(ssl::verify_peer);
            break;
        case TlsConfig::ClientAuthMode::required:
            context.set_verify_mode(ssl::verify_peer
                                    | ssl::verify_fail_if_no_peer_cert);
            break;
    }

    return context;
}

void HttpServer::run()
{
    // Resolve the configured public bind address once. Defaults to 0.0.0.0 (all
    // IPv4 interfaces), so existing deployments bind exactly as before; a
    // specific literal (127.0.0.1, ::1, an interface address) restricts
    // exposure (security review T-156). The CLI validates this as an IP
    // literal, but revalidate here (defence in depth) because HttpServer is
    // also constructed directly in tests: a malformed value fails fast with a
    // clear message rather than a cryptic asio throw deep in acceptor setup.
    boost::system::error_code bind_ec;
    const net::ip::address bind_address =
        net::ip::make_address(config_.http_bind_address, bind_ec);
    if (bind_ec) {
        throw std::runtime_error(
            "http_bind_address is not a valid IP address literal");
    }

    // Open/configure/bind/listen explicitly (rather than the single-arg
    // acceptor+endpoint constructor) so IPV6_V6ONLY can be set BEFORE bind. For
    // an IPv6 bind address we set v6-only = true so `--http-bind-address ::1`
    // (or any IPv6 literal) binds exactly that address family and does NOT also
    // accept mapped IPv4 connections — the flag binds precisely what it says,
    // and an operator who wants both families binds both explicitly (security
    // review T-156). For IPv4 the option does not apply.
    const auto open_bound_acceptor =
        [&](const tcp::endpoint& endpoint) -> std::unique_ptr<tcp::acceptor>
    {
        auto acceptor = std::make_unique<tcp::acceptor>(io_context_);
        acceptor->open(endpoint.protocol());
        acceptor->set_option(net::socket_base::reuse_address(true));
        if (endpoint.protocol() == tcp::v6()) {
            acceptor->set_option(net::ip::v6_only(true));
        }
        acceptor->bind(endpoint);
        acceptor->listen(net::socket_base::max_listen_connections);
        return acceptor;
    };

    if (config_.http_enabled) {
        http_acceptor_ =
            open_bound_acceptor(tcp::endpoint(bind_address, config_.http_port));
        auto do_accept_http = std::make_shared<std::function<void()>>();
        *do_accept_http = [this, do_accept_http]()
        {
            http_acceptor_->async_accept(
                [this, do_accept_http](const beast::error_code& ec,
                                       tcp::socket socket)
                {
                    if (!ec) {
                        std::make_shared<PlainSession>(std::move(socket),
                                                       config_)
                            ->run();
                    }
                    (*do_accept_http)();
                });
        };
        (*do_accept_http)();
        logStructured("INFO",
                      "http_listener_started",
                      {{"component", "http_server"},
                       {"bind_address", config_.http_bind_address},
                       {"port", std::to_string(config_.http_port)}});
    }

    if (config_.tls.enabled) {
        tls_context_ = std::make_shared<ssl::context>(buildTlsContext());
        const auto days =
            certExpiryDaysRemaining(config_.tls.certificate_chain_file);
        logStructured("INFO",
                      "tls_certificate_expiry",
                      {{"component", "tls"}, {"days", std::to_string(days)}});

        https_acceptor_ =
            open_bound_acceptor(tcp::endpoint(bind_address, config_.tls.port));
        auto do_accept_https = std::make_shared<std::function<void()>>();
        *do_accept_https = [this, do_accept_https]()
        {
            https_acceptor_->async_accept(
                [this, do_accept_https](const beast::error_code& ec,
                                        tcp::socket socket)
                {
                    if (!ec) {
                        std::make_shared<TlsSession>(
                            std::move(socket),
                            tls_context_,
                            config_,
                            tls_handshake_success_count_,
                            tls_handshake_failure_count_)
                            ->run();
                    }
                    (*do_accept_https)();
                });
        };
        (*do_accept_https)();
        logStructured("INFO",
                      "https_listener_started",
                      {{"component", "tls"},
                       {"bind_address", config_.http_bind_address},
                       {"port", std::to_string(config_.tls.port)}});
    }
}

void HttpServer::stop()
{
    beast::error_code ec;
    if (http_acceptor_ != nullptr) {
        http_acceptor_->cancel(ec);
        http_acceptor_->close(ec);
    }
    if (https_acceptor_ != nullptr) {
        https_acceptor_->cancel(ec);
        https_acceptor_->close(ec);
    }

    logStructured(
        "INFO",
        "tls_metrics",
        {{"component", "tls"},
         {"success", std::to_string(tls_handshake_success_count_.load())},
         {"failure", std::to_string(tls_handshake_failure_count_.load())}});
}

tcp::endpoint HttpServer::httpLocalEndpoint() const
{
    if (http_acceptor_ == nullptr) {
        return tcp::endpoint {};
    }
    beast::error_code ec;
    const tcp::endpoint ep = http_acceptor_->local_endpoint(ec);
    if (ec) {
        return tcp::endpoint {};
    }
    return ep;
}

void HttpServer::reloadTlsContext()
{
    if (!config_.tls.enabled) {
        return;
    }
    try {
        tls_context_ = std::make_shared<ssl::context>(buildTlsContext());
        metricsRegistry().tls_reload_success_total.fetch_add(1);
        logStructured("INFO", "tls context reloaded", {{"component", "tls"}});
    } catch (...) {
        metricsRegistry().tls_reload_failure_total.fetch_add(1);
        throw;
    }
}

}  // namespace url_shortener
