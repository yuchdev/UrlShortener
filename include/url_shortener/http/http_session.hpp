#pragma once

#include <atomic>
#include <memory>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

struct ServerConfig;

namespace url_shortener
{

/**
 * @brief Async HTTP (plain-text) session handling a single request-
 * response exchange over a TCP connection.
 *
 * Derives from `enable_shared_from_this` so the session extends its own
 * lifetime through Boost.Asio's async machinery: calling `run()` starts
 * the async read/write chain; the session is kept alive by shared_ptr
 * copies captured in each completion handler until the final `onWrite`
 * closes the socket.
 *
 * Lifetime: does not own `config`; the caller (`HttpServer`) must keep
 * it alive for the duration of all sessions it creates.
 */
class PlainSession : public std::enable_shared_from_this<PlainSession>
{
public:
    /**
     * @brief Takes ownership of `socket` and stores a reference to
     * `config`.
     * @param socket Accepted TCP socket; moved in and owned.
     * @param config Server-wide runtime configuration; must outlive
     *        this session object (and all its async continuations).
     */
    PlainSession(boost::asio::ip::tcp::socket socket,
                 const ServerConfig& config);

    /**
     * @brief Starts the async read chain with a 30-second deadline.
     * Must be called once after construction, typically as
     * `std::make_shared<PlainSession>(...)->run()`.
     */
    void run();

private:
    /**
     * @brief Boost.Asio completion handler called when the HTTP request
     * **header** has been read.  Chooses the body cap (the tracking cap
     * for a live `/api/v1/tracking/` target, otherwise
     * `config_.max_request_body_bytes`); a declared Content-Length over
     * the cap is refused with `413` immediately (before any body octet is
     * buffered), and the cap is installed on `parser_` so a chunked body
     * is refused while streaming — rather than after Beast's 1 MB default
     * buffer (G6 / threat model T-209).  Then starts reading the body.
     */
    void onReadHeader(const boost::beast::error_code& ec, std::size_t);

    /**
     * @brief Boost.Asio completion handler called when the HTTP request
     * body read completes (or fails the installed `body_limit`).  On a
     * `body_limit` failure it answers `413` (closing the connection)
     * without ever buffering the oversized body; otherwise it applies the
     * request-target-length limit, dispatches to `handleShortenerRequest`
     * (or issues an HTTPS redirect if `config_.http_redirect_to_https` is
     * set), records metrics, logs the completed request, then starts an
     * async write.
     */
    void onRead(const boost::beast::error_code& ec, std::size_t);

    /**
     * @brief Boost.Asio completion handler called when the response has
     * been fully written.  Performs a graceful TCP shutdown (send side).
     */
    void onWrite(const boost::beast::error_code&, std::size_t);

    ///< Owned TCP stream; wraps the accepted socket.
    boost::beast::tcp_stream socket_;

    ///< Per-request read buffer; reused for the single request this
    ///< session handles.
    boost::beast::flat_buffer buffer_;

    ///< Incremental parser for the single request; the header is read
    ///< first (`onReadHeader`) so a route-specific `body_limit` can be
    ///< installed before the body is streamed, then `release()`d into
    ///< `req_`.  This is the only per-request allocation the streaming
    ///< body cap adds (G6 / threat model T-209).
    boost::beast::http::request_parser<boost::beast::http::string_body> parser_;

    ///< `true` when the request target selected the tracking body cap in
    ///< `onReadHeader`; it picks the `413` error envelope on a `body_limit`
    ///< failure (tracking's fixed `payload_too_large` vs. the generic one).
    bool is_tracking_body_ = false;

    ///< Parsed HTTP request; released from `parser_` once the body is read.
    boost::beast::http::request<boost::beast::http::string_body> req_;

    ///< Response built by the handler; kept alive until `onWrite` fires.
    boost::beast::http::response<boost::beast::http::string_body> res_;

    ///< Not owned; must outlive this session and all its async
    ///< continuations.
    const ServerConfig& config_;
};

/**
 * @brief Async HTTPS (TLS) session handling a single request-response
 * exchange over a TLS-wrapped TCP connection.
 *
 * Derives from `enable_shared_from_this`; the session's lifetime is
 * extended through TLS handshake → async_read → async_write →
 * async_shutdown chain via shared_ptr copies captured in each
 * completion handler.
 *
 * Lifetime: does not own `config`, `success_counter`, or
 * `failure_counter`; all three must outlive this session and all its
 * async continuations.  The `ssl::context` referenced by `stream_` is
 * kept alive through OpenSSL's internal reference counting for the
 * duration of the session; the `context` shared_ptr is used only during
 * construction.
 */
class TlsSession : public std::enable_shared_from_this<TlsSession>
{
public:
    /**
     * @brief Takes ownership of `socket`, initialises `stream_` from
     * `*context`, and stores references to `config` and the handshake
     * counters.
     * @param socket          Accepted TCP socket; moved in and owned.
     * @param context         TLS context used to initialize the SSL
     *        stream; not stored as a member — the underlying `ssl::context`
     *        is kept alive by OpenSSL's internal reference counting.
     * @param config          Server-wide runtime configuration; must
     *        outlive this session and all its async continuations.
     * @param success_counter Atomic counter to increment on a successful
     *        TLS handshake; must outlive this session.
     * @param failure_counter Atomic counter to increment on a failed TLS
     *        handshake; must outlive this session.
     */
    TlsSession(boost::asio::ip::tcp::socket socket,
               std::shared_ptr<boost::asio::ssl::context> context,
               const ServerConfig& config,
               std::atomic<uint64_t>& success_counter,
               std::atomic<uint64_t>& failure_counter);

    /**
     * @brief Starts the TLS handshake with a 30-second deadline.
     * Must be called once after construction.
     */
    void run();

private:
    /**
     * @brief Boost.Asio completion handler called when the TLS handshake
     * completes.  Increments the appropriate counter; on success starts
     * an async read of the request header; on failure logs and returns.
     */
    void onHandshake(const boost::beast::error_code& ec);

    /**
     * @brief Boost.Asio completion handler called when the HTTP request
     * **header** has been read over TLS.  Chooses the body cap (the
     * tracking cap for a live `/api/v1/tracking/` target, otherwise
     * `config_.max_request_body_bytes`); a declared Content-Length over
     * the cap is refused with `413` before any body octet is buffered, and
     * the cap is installed so a chunked body is refused while streaming
     * (G6 / threat model T-209).  Then starts reading the body.
     */
    void onReadHeader(const boost::beast::error_code& ec, std::size_t);

    /**
     * @brief Boost.Asio completion handler called when the HTTP request
     * body read completes (or fails the installed `body_limit`) over TLS.
     * On a `body_limit` failure it answers `413` (closing the connection)
     * without buffering the oversized body; otherwise it applies request
     * limits, dispatches to `handleShortenerRequest`, records metrics,
     * logs, then starts an async write.
     */
    void onRead(const boost::beast::error_code& ec, std::size_t);

    /**
     * @brief Boost.Asio completion handler called when the response has
     * been fully written.  Starts the async TLS shutdown sequence.
     */
    void onWrite(const boost::beast::error_code&, std::size_t);

    /**
     * @brief Boost.Asio completion handler called when the TLS shutdown
     * exchange completes.  Closes the underlying TCP layer.
     */
    void onShutdown(const boost::beast::error_code&);

    ///< TLS stream owning the SSL state; wraps the accepted socket.
    boost::asio::ssl::stream<boost::beast::tcp_stream> stream_;

    ///< Per-request read buffer.
    boost::beast::flat_buffer buffer_;

    ///< Incremental parser for the single request; the header is read
    ///< first (`onReadHeader`) so a route-specific `body_limit` can be
    ///< installed before the body is streamed, then `release()`d into
    ///< `req_` (G6 / threat model T-209).
    boost::beast::http::request_parser<boost::beast::http::string_body> parser_;

    ///< `true` when the request target selected the tracking body cap in
    ///< `onReadHeader`; it picks the `413` error envelope on a `body_limit`
    ///< failure.
    bool is_tracking_body_ = false;

    ///< Parsed HTTP request; released from `parser_` once the body is read.
    boost::beast::http::request<boost::beast::http::string_body> req_;

    ///< Response built by the handler; kept alive until `onWrite` fires.
    boost::beast::http::response<boost::beast::http::string_body> res_;

    ///< Not owned; must outlive this session and all its async
    ///< continuations.
    const ServerConfig& config_;

    ///< Not owned; incremented in `onHandshake` on success.
    std::atomic<uint64_t>& success_counter_;

    ///< Not owned; incremented in `onHandshake` on failure.
    std::atomic<uint64_t>& failure_counter_;
};

}  // namespace url_shortener
