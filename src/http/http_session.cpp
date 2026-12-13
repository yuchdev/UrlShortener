#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

#include <boost/asio/dispatch.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/optional/optional.hpp>
#include <openssl/ssl.h>
#include <url_shortener/core/config.hpp>
#include <url_shortener/core/http_status.hpp>
#include <url_shortener/core/utils.hpp>
#include <url_shortener/http/http_server.hpp>
#include <url_shortener/http/http_session.hpp>
#include <url_shortener/http/request_handlers.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>

namespace url_shortener
{

namespace beast = boost::beast;
namespace http = beast::http;
namespace net = boost::asio;
using tcp = net::ip::tcp;
namespace ssl = net::ssl;

namespace
{
constexpr auto request_timeout = std::chrono::seconds(30);
constexpr const char* internal_request_id_header = "X-Internal-Request-Id";

///< Prefix of the public tracking ingest resource family (Task 06.0 subtask
///< 03). A request target under this prefix is body-capped at the tracking
///< limit, but only while the tracking routes are actually live.
constexpr std::string_view tracking_target_prefix = "/api/v1/tracking/";

/**
 * @brief Chooses the Beast parser `body_limit` for a request target, used by
 * both the plain and TLS sessions so the streaming body cap lives in one place.
 *
 * The cheap-prefix rule: a target under `/api/v1/tracking/` is capped at the
 * tracking limit **only when the tracking routes are live** (the process-wide
 * ingest service is installed); otherwise, and for every other target, the
 * generic `max_request_body_bytes` applies. This mirrors the router's own
 * conditional registration (a tracking POST with tracking off is an unmatched
 * route and keeps the normal cap). The session does no other per-route logic.
 *
 * @param config The server configuration supplying both caps.
 * @param target The raw request target (path plus optional query string).
 * @param is_tracking_out Set to `true` when the tracking cap was chosen, so the
 *        caller can select the matching `413` error envelope.
 * @return The `body_limit` in bytes to install on the parser before the body is
 *         read: `config.fingerprint.tracking_max_body_bytes` for a live
 * tracking target, otherwise `config.max_request_body_bytes`.
 */
std::uint64_t chooseBodyLimit(const ServerConfig& config,
                              std::string_view target,
                              bool& is_tracking_out)
{
    const bool is_tracking_path = target.size() >= tracking_target_prefix.size()
        && target.compare(
               0, tracking_target_prefix.size(), tracking_target_prefix)
            == 0;
    is_tracking_out = is_tracking_path
        && tracking::global_tracking_ingest_service() != nullptr;
    return is_tracking_out
        ? static_cast<std::uint64_t>(config.fingerprint.tracking_max_body_bytes)
        : static_cast<std::uint64_t>(config.max_request_body_bytes);
}

/**
 * @brief Builds the `413 Payload Too Large` response for an over-limit body,
 * reusing the exact envelopes the pre-streaming checks produced today.
 *
 * @param req The request (header already parsed) for version/keep-alive
 *        mirroring; no request body is reflected (threat model T-211).
 * @param config Server configuration (standard headers/envelope).
 * @param is_tls `true` on the HTTPS listener.
 * @param is_tracking `true` when the tracking cap was the limit, which selects
 *        the tracking handler's fixed `invalid tracking request` message;
 *        otherwise the generic `request body too large` message.
 * @return The `413` response, code `payload_too_large`.
 */
http::response<http::string_body> makeBodyTooLargeResponse(
    const http::request<http::string_body>& req,
    const ServerConfig& config,
    bool is_tls,
    bool is_tracking)
{
    return makeApiErrorResponse(req,
                                config,
                                is_tls,
                                toUnsigned(http::status::payload_too_large),
                                "payload_too_large",
                                is_tracking ? "invalid tracking request" : "request body too large");
}
}  // namespace

// PlainSession implementation

PlainSession::PlainSession(tcp::socket socket, const ServerConfig& config)
    : socket_(std::move(socket))
    , config_(config)
{
}

void PlainSession::run()
{
    socket_.expires_after(request_timeout);
    // Read the header first so onReadHeader can install a route-specific
    // body_limit before the body is streamed (the whole 30s deadline covers
    // header + body, exactly as the single async_read did before). Disable the
    // parser's default body_limit until the route is known: Beast checks a
    // declared Content-Length against the limit at header completion, so a
    // limit installed after async_read_header would miss Content-Length bodies
    // (it is applied manually in onReadHeader instead).
    parser_.body_limit(boost::none);
    http::async_read_header(
        socket_,
        buffer_,
        parser_,
        beast::bind_front_handler(&PlainSession::onReadHeader,
                                  shared_from_this()));
}

void PlainSession::onReadHeader(const beast::error_code& ec, std::size_t)
{
    if (ec) {
        metricsRegistry().parse_errors_total.fetch_add(1);
        return;
    }

    const auto target = parser_.get().target();
    const std::uint64_t limit =
        chooseBodyLimit(config_,
                        std::string_view(target.data(), target.size()),
                        is_tracking_body_);

    // A declared Content-Length over the route's limit is refused now, before
    // any body octet is read or buffered (G6 / threat model T-209). The
    // envelope matches the pre-streaming check (tracking vs. generic 413).
    const boost::optional<std::uint64_t> content_length =
        parser_.content_length();
    if (content_length.has_value() && *content_length > limit) {
        req_ = parser_.release();
        metricsRegistry().malformed_requests_total.fetch_add(1);
        res_ =
            makeBodyTooLargeResponse(req_, config_, false, is_tracking_body_);
        http::async_write(socket_,
                          res_,
                          beast::bind_front_handler(&PlainSession::onWrite,
                                                    shared_from_this()));
        return;
    }

    // No interim `100 Continue` is sent for an `Expect: 100-continue` request:
    // this is intentional and unchanged from the prior single `async_read`
    // (Beast never auto-sends the interim), so a client that waits for it
    // stalls only until its own fallback timeout, bounded by the 30s connection
    // deadline — no behaviour regression from the header-first split (L1).
    //
    // For a chunked body (no Content-Length) the limit is enforced
    // incrementally as chunks arrive, so installing it here caps the stream.
    parser_.body_limit(limit);
    http::async_read(
        socket_,
        buffer_,
        parser_,
        beast::bind_front_handler(&PlainSession::onRead, shared_from_this()));
}

void PlainSession::onRead(const beast::error_code& ec, std::size_t)
{
    if (ec == http::error::body_limit) {
        // A chunked body exceeded the installed limit and was refused while
        // streaming (never fully buffered). Answer 413 with the same envelope
        // the pre-streaming check produces, then close.
        req_ = parser_.release();
        metricsRegistry().malformed_requests_total.fetch_add(1);
        res_ =
            makeBodyTooLargeResponse(req_, config_, false, is_tracking_body_);
        http::async_write(socket_,
                          res_,
                          beast::bind_front_handler(&PlainSession::onWrite,
                                                    shared_from_this()));
        return;
    }
    if (ec) {
        metricsRegistry().parse_errors_total.fetch_add(1);
        return;
    }

    req_ = parser_.release();

    const RequestContext ctx {resolveRequestId(req_, config_),
                              routeLabelFor(std::string(req_.target())),
                              std::chrono::steady_clock::now()};
    req_.set(internal_request_id_header, ctx.request_id);
    metricsRegistry().inflight_requests.fetch_add(1);

    if (req_.target().size() > config_.max_request_target_length) {
        metricsRegistry().malformed_requests_total.fetch_add(1);
        res_ = makeApiErrorResponse(req_,
                                    config_,
                                    false,
                                    toUnsigned(http::status::uri_too_long),
                                    "target_too_large",
                                    "request target too large");
    }
    else if (config_.http_redirect_to_https && config_.tls.enabled) {
        res_ = makeRedirectResponse(req_, config_);
    }
    else {
        // Resolve the TCP peer only for management-plane targets (/api/...),
        // which key the create throttle on it (threat model T-75). The redirect
        // fast path must not resolve the peer (contract C10 / threat model
        // T-83), so remote_endpoint() is skipped for it entirely. On any
        // remote_endpoint error pass std::nullopt (fail-closed: no throttle
        // key, never a guessed address). The address is never logged (client
        // PII, threat model T-70/T-84).
        std::optional<net::ip::address> peer;
        if (targetRequiresPeer(
                std::string_view(req_.target().data(), req_.target().size())))
        {
            beast::error_code peer_ec;
            const auto endpoint = socket_.socket().remote_endpoint(peer_ec);
            if (!peer_ec) {
                peer = endpoint.address();
            }
        }
        res_ = handleShortenerRequest(req_, config_, false, peer);
    }

    metricsRegistry().inflight_requests.fetch_sub(1);
    recordHttpMetric(req_, ctx.route_label, res_.result_int());
    const auto latency_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - ctx.started_at)
            .count();
    logStructured(
        "INFO",
        "request completed",
        {{"component", "url_shortener"},
         {"request_id", ctx.request_id},
         {"method", std::string(req_.method_string())},
         {"path", std::string(req_.target())},
         {"route", ctx.route_label},
         {"status", std::to_string(res_.result_int())},
         {"response_size", std::to_string(res_.payload_size().value_or(0))},
         {"latency_ms", std::to_string(latency_ms)}});

    http::async_write(
        socket_,
        res_,
        beast::bind_front_handler(&PlainSession::onWrite, shared_from_this()));
}

void PlainSession::onWrite(const beast::error_code&, std::size_t)
{
    beast::error_code ignored;
    socket_.socket().shutdown(tcp::socket::shutdown_send, ignored);
}

// TlsSession implementation

TlsSession::TlsSession(tcp::socket socket,
                       std::shared_ptr<ssl::context> context,
                       const ServerConfig& config,
                       std::atomic<uint64_t>& success_counter,
                       std::atomic<uint64_t>& failure_counter)
    : stream_(std::move(socket), *context)
    , config_(config)
    , success_counter_(success_counter)
    , failure_counter_(failure_counter)
{
}

void TlsSession::run()
{
    beast::get_lowest_layer(stream_).expires_after(request_timeout);
    stream_.async_handshake(ssl::stream_base::server,
                            beast::bind_front_handler(&TlsSession::onHandshake,
                                                      shared_from_this()));
}

void TlsSession::onHandshake(const beast::error_code& ec)
{
    if (ec) {
        ++failure_counter_;
        logStructured("ERROR",
                      "tls_handshake_failed",
                      {{"component", "tls"}, {"error", ec.message()}});
        return;
    }

    ++success_counter_;
    auto* ssl_handle = stream_.native_handle();
    logStructured("INFO",
                  "tls_handshake_success",
                  {{"component", "tls"},
                   {"version", SSL_get_version(ssl_handle)},
                   {"cipher", SSL_get_cipher_name(ssl_handle)}});

    beast::get_lowest_layer(stream_).expires_after(request_timeout);
    // Disable the default body_limit until the route is known (see
    // PlainSession::run); it is applied manually in onReadHeader.
    parser_.body_limit(boost::none);
    http::async_read_header(stream_,
                            buffer_,
                            parser_,
                            beast::bind_front_handler(&TlsSession::onReadHeader,
                                                      shared_from_this()));
}

void TlsSession::onReadHeader(const beast::error_code& ec, std::size_t)
{
    if (ec) {
        metricsRegistry().parse_errors_total.fetch_add(1);
        return;
    }

    const auto target = parser_.get().target();
    const std::uint64_t limit =
        chooseBodyLimit(config_,
                        std::string_view(target.data(), target.size()),
                        is_tracking_body_);

    const boost::optional<std::uint64_t> content_length =
        parser_.content_length();
    if (content_length.has_value() && *content_length > limit) {
        req_ = parser_.release();
        metricsRegistry().malformed_requests_total.fetch_add(1);
        res_ = makeBodyTooLargeResponse(req_, config_, true, is_tracking_body_);
        http::async_write(stream_,
                          res_,
                          beast::bind_front_handler(&TlsSession::onWrite,
                                                    shared_from_this()));
        return;
    }

    // No interim `100 Continue` is sent for an `Expect: 100-continue` request
    // (intentional, unchanged from the prior single `async_read`); see the
    // matching note in PlainSession::onReadHeader (L1).
    parser_.body_limit(limit);
    http::async_read(
        stream_,
        buffer_,
        parser_,
        beast::bind_front_handler(&TlsSession::onRead, shared_from_this()));
}

void TlsSession::onRead(const beast::error_code& ec, std::size_t)
{
    if (ec == http::error::body_limit) {
        // Chunked body over the limit refused while streaming; answer 413 with
        // the same envelope the pre-streaming check produces and close.
        req_ = parser_.release();
        metricsRegistry().malformed_requests_total.fetch_add(1);
        res_ = makeBodyTooLargeResponse(req_, config_, true, is_tracking_body_);
        http::async_write(stream_,
                          res_,
                          beast::bind_front_handler(&TlsSession::onWrite,
                                                    shared_from_this()));
        return;
    }
    if (ec) {
        metricsRegistry().parse_errors_total.fetch_add(1);
        return;
    }

    req_ = parser_.release();

    const RequestContext ctx {resolveRequestId(req_, config_),
                              routeLabelFor(std::string(req_.target())),
                              std::chrono::steady_clock::now()};
    req_.set(internal_request_id_header, ctx.request_id);
    metricsRegistry().inflight_requests.fetch_add(1);

    if (req_.target().size() > config_.max_request_target_length) {
        metricsRegistry().malformed_requests_total.fetch_add(1);
        res_ = makeApiErrorResponse(req_,
                                    config_,
                                    true,
                                    toUnsigned(http::status::uri_too_long),
                                    "target_too_large",
                                    "request target too large");
    }
    else {
        // Resolve the TCP peer off the lowest (TCP) layer only for
        // management-plane targets (/api/...) that key the create throttle
        // (threat model T-75). The redirect fast path must not resolve the peer
        // (contract C10 / threat model T-83), so remote_endpoint() is skipped
        // for it. remote_endpoint error -> std::nullopt (fail-closed). Never
        // logged (client PII, threat model T-70/T-84).
        std::optional<net::ip::address> peer;
        if (targetRequiresPeer(
                std::string_view(req_.target().data(), req_.target().size())))
        {
            beast::error_code peer_ec;
            const auto endpoint =
                beast::get_lowest_layer(stream_).socket().remote_endpoint(
                    peer_ec);
            if (!peer_ec) {
                peer = endpoint.address();
            }
        }
        res_ = handleShortenerRequest(req_, config_, true, peer);
    }

    metricsRegistry().inflight_requests.fetch_sub(1);
    recordHttpMetric(req_, ctx.route_label, res_.result_int());
    const auto latency_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - ctx.started_at)
            .count();
    logStructured(
        "INFO",
        "request completed",
        {{"component", "url_shortener"},
         {"request_id", ctx.request_id},
         {"method", std::string(req_.method_string())},
         {"path", std::string(req_.target())},
         {"route", ctx.route_label},
         {"status", std::to_string(res_.result_int())},
         {"response_size", std::to_string(res_.payload_size().value_or(0))},
         {"latency_ms", std::to_string(latency_ms)}});

    http::async_write(
        stream_,
        res_,
        beast::bind_front_handler(&TlsSession::onWrite, shared_from_this()));
}

void TlsSession::onWrite(const beast::error_code&, std::size_t)
{
    beast::get_lowest_layer(stream_).expires_after(request_timeout);
    stream_.async_shutdown(
        beast::bind_front_handler(&TlsSession::onShutdown, shared_from_this()));
}

void TlsSession::onShutdown(const beast::error_code&)
{
    beast::get_lowest_layer(stream_).close();
}

}  // namespace url_shortener
