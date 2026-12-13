#include <chrono>
#include <exception>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>

#include "url_shortener/http/admin_http_server.hpp"

#include <boost/assert.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

#include "url_shortener/core/http_status.hpp"
#include "url_shortener/http/admin_io_backoff.hpp"
#include "url_shortener/http/request_handlers.hpp"
#include "url_shortener/observability/logger_factory.hpp"

namespace url_shortener
{

namespace beast = boost::beast;
namespace bhttp = beast::http;
namespace net = boost::asio;
using tcp = net::ip::tcp;

namespace
{

constexpr auto k_admin_request_timeout = std::chrono::seconds(30);
constexpr const char* k_internal_request_id_header = "X-Internal-Request-Id";

/**
 * @brief One plain-HTTP admin connection: read one request, dispatch, reply.
 *
 * Applies the request-hardening target/body caps before dispatch (threat model
 * T-140/R12). Resolves the TCP peer for the throttle-key/audit seam (the admin
 * listener is low-volume and loopback, so the redirect fast path's "do not
 * resolve the peer" rule does not apply here). Never logs the request body
 * (it may carry a password; ADR 0004 §2).
 *
 * Lifetime: keeps itself alive via `shared_from_this` across async operations;
 * borrows the server's `ServerConfig` and `AdminRouter` by reference, both of
 * which outlive every session.
 */
class AdminPlainSession : public std::enable_shared_from_this<AdminPlainSession>
{
public:
    AdminPlainSession(tcp::socket socket,
                      const ServerConfig& config,
                      const admin::AdminRouter& router)
        : stream_(std::move(socket))
        , config_(config)
        , router_(router)
    {
    }

    void run()
    {
        stream_.expires_after(k_admin_request_timeout);
        // Bound the body WHILE reading (request-hardening T-140/R12): install a
        // parser body_limit equal to the largest body the admin listener
        // accepts (the listener-wide request-hardening cap). An over-cap body —
        // including a pre-authentication login POST on loopback — is refused
        // with 413 during the read (Beast checks a declared Content-Length at
        // header completion and a chunked body incrementally), so the process
        // never buffers an arbitrarily large body before answering. The tighter
        // per-command caps are still enforced in the command layer; the Beast
        // default header_limit (8 KB) bounds the request line/target at read
        // time, with the tighter max_request_target_length refusal applied
        // below.
        parser_.body_limit(config_.max_request_body_bytes);
        bhttp::async_read(stream_,
                          buffer_,
                          parser_,
                          beast::bind_front_handler(&AdminPlainSession::onRead,
                                                    shared_from_this()));
    }

private:
    void onRead(const beast::error_code& ec, std::size_t)
    {
        if (ec == bhttp::error::body_limit) {
            // Over-cap body refused WHILE reading, never fully buffered. Answer
            // a fixed 413 built from the parsed header (the header completed
            // before the body limit tripped), decorated like every admin
            // response.
            req_ = parser_.get();
            req_.set(k_internal_request_id_header,
                     resolveRequestId(req_, config_));
            res_ = makeApiErrorResponse(req_,
                                        config_,
                                        false,
                                        toUnsigned(bhttp::status::payload_too_large),
                                        "payload_too_large",
                                        "request body too large");
            admin::decorateAdminApiResponse(res_);
            bhttp::async_write(
                stream_,
                res_,
                beast::bind_front_handler(&AdminPlainSession::onWrite,
                                          shared_from_this()));
            return;
        }
        if (ec) {
            return;
        }
        req_ = parser_.release();

        req_.set(k_internal_request_id_header, resolveRequestId(req_, config_));

        // These error responses are built OUTSIDE AdminRouter::dispatch (the
        // request-hardening 414/413 caps run before dispatch, the 503 in the
        // catch below runs after it threw), so they bypass dispatch's own
        // header choke point. Decorate each with the base admin security
        // headers (nosniff/Referrer-Policy/X-Frame-Options/no-store) so every
        // admin response — including these — is uniform (close-review R2-N1).
        // The decoration is applied per-branch and never to a static-asset
        // response, which only dispatch can produce and which carries its own
        // headers.
        if (req_.target().size() > config_.max_request_target_length) {
            res_ = makeApiErrorResponse(req_,
                                        config_,
                                        false,
                                        toUnsigned(bhttp::status::uri_too_long),
                                        "target_too_large",
                                        "request target too large");
            admin::decorateAdminApiResponse(res_);
        }
        else if (req_.body().size() > config_.max_request_body_bytes) {
            // Defense in depth: the parser body_limit (set in run()) already
            // refuses an over-cap body at read time with 413, so on success the
            // body is within the cap and this branch is normally unreachable;
            // it stays as a belt-and-braces guard.
            res_ = makeApiErrorResponse(req_,
                                        config_,
                                        false,
                                        toUnsigned(bhttp::status::payload_too_large),
                                        "payload_too_large",
                                        "request body too large");
            admin::decorateAdminApiResponse(res_);
        }
        else {
            std::optional<net::ip::address> peer;
            beast::error_code peer_ec;
            const auto endpoint = stream_.socket().remote_endpoint(peer_ec);
            if (!peer_ec) {
                peer = endpoint.address();
            }
            // Admin listener is plain HTTP on loopback: is_tls == false, so the
            // session cookie's Secure flag is correctly omitted (R7).
            //
            // Exception boundary (close-review H1): a SOCI "database is locked"
            // (or any throw) from the login / session-validation / audit-append
            // path must be contained here, never unwind out of this completion
            // handler into io_context::run() and abort the whole process. Any
            // escaping exception becomes a fixed, value-free 503 in the admin
            // error envelope. Login therefore returns a generic failure without
            // revealing whether the credentials were right, and session
            // validation FAILS CLOSED (an unauthenticated 503, never treated as
            // authenticated). The SOCI `what()` is deliberately NOT logged or
            // surfaced: it can echo the DB path/DSN (T-211). The `busy` code is
            // the existing 503 vocabulary (CommandErrorCode::busy) and matches
            // a lock-contention condition.
            try {
                res_ = router_.dispatch(req_, config_, false, peer);
            } catch (const std::exception&) {
                observability::LoggerFactory::Component("admin").error(
                    "admin_request_unhandled_exception", {});
                res_ = makeApiErrorResponse(req_,
                                            config_,
                                            false,
                                            toUnsigned(bhttp::status::service_unavailable),
                                            "busy",
                                            "service temporarily unavailable");
                // The exception escaped dispatch, so this 503 never passed
                // through dispatch's header choke point: decorate it here so it
                // carries the same nosniff/no-store/frame headers as every
                // other admin response (close-review R2-N1).
                admin::decorateAdminApiResponse(res_);
            }
        }

        bhttp::async_write(
            stream_,
            res_,
            beast::bind_front_handler(&AdminPlainSession::onWrite,
                                      shared_from_this()));
    }

    void onWrite(const beast::error_code&, std::size_t)
    {
        beast::error_code ignored;
        stream_.socket().shutdown(tcp::socket::shutdown_send, ignored);
    }

    beast::tcp_stream stream_;
    const ServerConfig& config_;
    const admin::AdminRouter& router_;
    beast::flat_buffer buffer_;
    ///< Parses the one request with a read-time body_limit (set in run()) so an
    ///< over-cap body is refused while reading, never fully buffered.
    bhttp::request_parser<bhttp::string_body> parser_;
    bhttp::request<bhttp::string_body> req_;
    bhttp::response<bhttp::string_body> res_;
};

}  // namespace

AdminHttpServer::AdminHttpServer(const ServerConfig& config,
                                 admin::AdminRouter router)
    : io_context_()
    , work_guard_(net::make_work_guard(io_context_))
    , config_(config)
    , router_(std::move(router))
{
}

AdminHttpServer::~AdminHttpServer()
{
    stop();
}

void AdminHttpServer::run()
{
    if (thread_.joinable()) {
        return;  // already running
    }
    // Support start -> stop -> start again: stop() reset the work guard and let
    // the loop drain, leaving the io_context runnable only after restart().
    // Both are no-ops on the very first run (a fresh io_context), so this is
    // always safe here.
    io_context_.restart();
    work_guard_.emplace(net::make_work_guard(io_context_));
    beast::error_code ec;
    const net::ip::address bind_addr =
        net::ip::make_address(config_.admin.bind_address, ec);
    if (ec) {
        throw std::runtime_error("admin: invalid bind address");
    }
    const tcp::endpoint endpoint(bind_addr, config_.admin.port);
    acceptor_ = std::make_unique<tcp::acceptor>(io_context_);
    acceptor_->open(endpoint.protocol(), ec);
    if (ec) {
        throw std::runtime_error("admin: acceptor open failed");
    }
    acceptor_->set_option(net::socket_base::reuse_address(true), ec);
    acceptor_->bind(endpoint, ec);
    if (ec) {
        throw std::runtime_error("admin: bind failed");
    }
    acceptor_->listen(net::socket_base::max_listen_connections, ec);
    if (ec) {
        throw std::runtime_error("admin: listen failed");
    }
    doAccept();

    // Drive this server's own io_context on a dedicated thread so the admin
    // login path (PBKDF2 + blocking SQLite) can never block the public
    // listener's io thread (threat model IMPL-3).
    //
    // Resilient run loop (close-review H1, defense in depth): the per-request
    // boundary in AdminPlainSession::onRead already contains handler throws,
    // but should an exception ever escape a completion handler it must not
    // terminate the admin thread (and with it the whole process). Catch it, log
    // once without secrets, and resume run() so the admin plane keeps serving;
    // a normal return (work exhausted on stop()) breaks the loop.
    //
    // Bounded backoff (close-review R2-N2): a persistently-throwing condition
    // (e.g. sustained allocation failure) must not re-enter run() in a tight
    // spin and peg a core. After each escaping throw, sleep a geometric backoff
    // (doubling from a few ms to a ~1 s cap); a run() that executed for a quiet
    // period before throwing resets the backoff. The policy is the pure
    // function nextAdminIoBackoff (unit-tested in admin__90).
    thread_ = std::thread(
        [this]()
        {
            const AdminIoBackoffConfig backoff_cfg;
            std::chrono::milliseconds backoff {0};
            for (;;) {
                const auto started = std::chrono::steady_clock::now();
                try {
                    io_context_.run();
                    break;
                } catch (const std::exception&) {
                    observability::LoggerFactory::Component("admin").error(
                        "admin_io_unhandled_exception", {});
                }
                const auto ran =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - started);
                backoff = nextAdminIoBackoff(backoff, ran, backoff_cfg);
                std::this_thread::sleep_for(backoff);
            }
        });
}

void AdminHttpServer::stop()
{
    // Idempotent and safe when never started: once the thread has been joined
    // (or run() was never called) there is nothing to tear down.
    if (!thread_.joinable()) {
        return;
    }
    // Deterministic shutdown with no reliance on handler/destructor ordering:
    // post a single handler that runs ON THE ADMIN IO THREAD, cancels+closes
    // the acceptor (so the pending async_accept completes with
    // operation_aborted and doAccept does not re-arm), and only THEN releases
    // the work guard. Because the cancel and the guard-reset happen in the same
    // handler, the cancel is guaranteed to have executed before the loop is
    // allowed to drain. We do NOT call io_context_.stop(): letting run() return
    // once work is exhausted lets in-flight sessions finish (or hit their 30s
    // request timeout) cleanly.
    net::post(io_context_,
              [this]()
              {
                  if (acceptor_) {
                      beast::error_code ignored;
                      acceptor_->cancel(ignored);
                      acceptor_->close(ignored);
                  }
                  work_guard_.reset();
              });
    // stop() MUST be called from a thread other than the admin io thread:
    // joining the admin thread from within itself would deadlock. The doc
    // contract says the caller is the main/signal/destructor thread; assert it
    // (01.0 review item) so a future mis-wiring fails loudly in debug builds.
    BOOST_ASSERT(std::this_thread::get_id() != thread_.get_id());
    thread_.join();
}

std::uint16_t AdminHttpServer::boundPort() const
{
    if (!acceptor_ || !acceptor_->is_open()) {
        return 0;
    }
    beast::error_code ec;
    const auto endpoint = acceptor_->local_endpoint(ec);
    return ec ? 0 : endpoint.port();
}

void AdminHttpServer::doAccept()
{
    acceptor_->async_accept(
        net::make_strand(io_context_),
        [this](const beast::error_code& ec, tcp::socket socket)
        {
            if (!ec) {
                std::make_shared<AdminPlainSession>(
                    std::move(socket), config_, router_)
                    ->run();
            }
            if (acceptor_ && acceptor_->is_open()) {
                doAccept();
            }
        });
}

}  // namespace url_shortener
