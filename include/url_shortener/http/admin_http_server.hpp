#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <thread>

#include <boost/asio.hpp>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/core/config.hpp"

namespace url_shortener
{

/**
 * @brief The dedicated loopback admin-console listener (ADR 0004 §1).
 *
 * A sibling of @ref HttpServer that runs on its **own** `io_context` driven by
 * its **own** dedicated thread (threat model 0002-01.0 IMPL-3). This isolates
 * the admin login path's synchronous PBKDF2 and blocking SQLite I/O from the
 * public `HttpServer`'s single redirect-fast-path io thread, so a burst of
 * admin logins can never cause head-of-line blocking of public redirects. It
 * owns its own TCP acceptor bound to `config.admin.bind_address` (loopback
 * only; a non-loopback bind is refused at config validation) and dispatches
 * each connection's request to the owned @ref admin::AdminRouter. It applies
 * the request-hardening caps on its acceptor (threat model T-140/R12) and never
 * enables request-body logging (the admin body may carry a password; ADR 0004
 * §2). Because it is a separate acceptor with its own router, `/admin/...` can
 * never fall into the public router's generic `/{path}` URI-store fallback.
 *
 * Constructed only in server mode and only when `config.admin.enabled`, so
 * `cmd`/`tui`/`serve-stdio` create no thread and bind nothing (contract C5).
 *
 * **Thread-safety of shared state.** The admin thread touches: (1) the global
 * `LoggerFactory` sinks — thread-safe; (2) the process-wide `JobRunner` via the
 * admin runtime — **not** exercised by this subtask's only admin command
 * (`auth.me`), which reads solely from the session-derived `CallerContext`; (3)
 * `app::LinkBackend::store()` via the admin runtime's link service — again not
 * reached by `auth.me`. The admin auth stack it drives (the SOCI session,
 * `AuthBrokerService`, login `IRateLimiter`) is constructed on the main thread
 * before @ref run starts the admin thread (a happens-before) and thereafter
 * used **only** from the admin thread, so there is no data race. A future admin
 * command that reads or writes the shared link store concurrently with the
 * public thread must add synchronization (or run on a strand) before it is
 * registered.
 *
 * Lifetime: borrows `ServerConfig` by reference for the process lifetime (reads
 * `config.admin`); not owned. Owns the @ref admin::AdminRouter (moved in),
 * whose middleware/endpoints borrow the auth service and command registry the
 * caller must keep alive at least as long as this server. The destructor stops
 * and joins the thread if @ref stop was not already called.
 */
class AdminHttpServer
{
public:
    /**
     * @brief Stores the `ServerConfig` reference and moves the router in; does
     * not start listening or spawn the thread.
     * @param config Runtime configuration; borrowed by reference (reads
     * `config.admin`). Must outlive this object.
     * @param router The admin request dispatcher; moved in and owned.
     */
    AdminHttpServer(const ServerConfig& config, admin::AdminRouter router);

    /**
     * @brief Non-copyable, non-movable (owns a running thread and an acceptor
     * bound to `this`).
     */
    AdminHttpServer(const AdminHttpServer&) = delete;
    AdminHttpServer& operator=(const AdminHttpServer&) = delete;

    /**
     * @brief Stops and joins the admin thread if still running.
     */
    ~AdminHttpServer();

    /**
     * @brief Opens the loopback acceptor and starts the dedicated admin thread.
     *
     * The thread drives this server's own `io_context`. A no-op if already
     * running. Restart is supported: after a @ref stop the same object may be
     * `run()` again (it re-opens the acceptor on a fresh work guard and calls
     * `io_context::restart()` first), so the start/stop lifecycle is reusable.
     * @throws std::runtime_error if the bind address is unparseable or the
     * acceptor cannot bind/listen.
     */
    void run();

    /**
     * @brief Cancels the acceptor and drains the admin `io_context`, then joins
     * the thread.
     *
     * Deterministic: a single handler posted to the admin io thread cancels and
     * closes the acceptor and only then releases the work guard, so the cancel
     * is guaranteed to run before the loop drains — there is no reliance on
     * handler or destructor ordering and `io_context::stop()` is never called,
     * so in-flight sessions complete (or hit their request timeout) rather than
     * being aborted mid-write. Idempotent and safe to call when the server was
     * never started (a no-op). Must be called from a thread other than the
     * admin thread (typically the main thread's signal handler or the
     * destructor).
     */
    void stop();

    /**
     * @brief The port the acceptor is bound to, for diagnostics/tests.
     * @return The local port after @ref run, or `0` before binding.
     */
    std::uint16_t boundPort() const;

private:
    ///< Accepts the next connection and re-arms itself.
    void doAccept();

    ///< This server's own event loop, driven by @ref thread_.
    boost::asio::io_context io_context_;

    ///< Keeps @ref io_context_ running even when momentarily idle between
    ///< accepts; reset in @ref stop (on the admin thread, after the acceptor is
    ///< closed) so `run()` drains and returns, and re-engaged by @ref run on a
    ///< restart. Held in an `optional` because `executor_work_guard` is not
    ///< assignable, so re-arming it uses `emplace`/`reset`.
    std::optional<boost::asio::executor_work_guard<
        boost::asio::io_context::executor_type>>
        work_guard_;

    ///< Runtime configuration; borrowed by reference, must outlive this object.
    const ServerConfig& config_;

    ///< The admin request dispatcher; owned.
    admin::AdminRouter router_;

    ///< The loopback TCP acceptor; null until @ref run.
    std::unique_ptr<boost::asio::ip::tcp::acceptor> acceptor_;

    ///< The dedicated admin io thread; joinable only between @ref run and
    ///< @ref stop.
    std::thread thread_;
};

}  // namespace url_shortener
