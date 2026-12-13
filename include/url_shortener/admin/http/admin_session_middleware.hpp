#pragma once

#include <memory>
#include <optional>
#include <string>

#include <boost/asio/ip/address.hpp>

#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/core/http_status.hpp"
#include "url_shortener/http/handler_types.hpp"

namespace url_shortener::admin
{

class AdminAuthService;
class PersistentAuditSink;

/**
 * @brief The process-wide default `SystemClock` used when no clock is injected.
 * @return A reference to a function-local static `SystemClock` (program
 * lifetime).
 */
IClock& defaultAdminClock();

/**
 * @brief The process-wide default clock as a shared handle.
 *
 * A non-deleting `std::shared_ptr` over @ref defaultAdminClock: the clock is a
 * function-local static (program lifetime), so the handle never dangles and
 * lets every admin component hold its clock uniformly by `shared_ptr`.
 * @return A non-null, non-owning shared handle to the default `SystemClock`.
 */
std::shared_ptr<const IClock> defaultAdminClockPtr();

/**
 * @brief The outcome of @ref AdminSessionMiddleware::authorize for one request.
 *
 * On success @ref authorized is `true` and @ref caller / @ref csrf_token are
 * populated for the wrapped handler; otherwise @ref status / @ref error_code /
 * @ref message describe the short-circuit error the transport renders via
 * `makeApiErrorResponse`. The caller never switches on @ref error_code.
 */
struct AdminAuthDecision
{
    ///< `true` when the request passed host, session, idle, and (for mutating
    ///< methods) content-type/origin/CSRF checks.
    bool authorized = false;

    ///< HTTP status for the short-circuit error; meaningful when
    ///< `!authorized`.
    unsigned status = toUnsigned(boost::beast::http::status::unauthorized);

    ///< Machine-readable error code (`not_authenticated` / `csrf_failed` /
    ///< `unsupported_media_type`); meaningful when `!authorized`.
    std::string error_code;

    ///< Fixed, value-free human message; meaningful when `!authorized`.
    std::string message;

    ///< The session-derived caller handed to the wrapped admin handler; the
    ///< sole authorization input the registry reads (contract C7). Populated
    ///< only when @ref authorized.
    commands::CallerContext caller;

    ///< The derived CSRF token (`hex(HMAC(csrf_key, session.id))`) the
    ///< `auth.me` handler echoes to the SPA; populated only when @ref
    ///< authorized.
    std::string csrf_token;

    ///< The raw session token read from the cookie, carried so a handler (e.g.
    ///< logout) can act on it; never logged, never placed in a command.
    ///< Populated only when @ref authorized.
    std::string raw_token;

    ///< The authenticated session id (the broker's stable session identifier,
    ///< distinct from the raw token). Used only as the per-session rate-limit
    ///< key for the list adapter (security review T-150); never logged, never
    ///< placed in a command. Populated only when @ref authorized.
    std::string session_id;
};

/**
 * @brief Transport-auth gate wrapping every `/admin/api/v1/` handler except
 * `POST /auth/login` and the static assets (ADR 0004 §2).
 *
 * Per request it enforces, in order: a strict `Host` allowlist (DNS-rebinding
 * defence, threat model T-132/R3); session introspection against
 * `AuthBrokerService` via @ref AdminAuthService (missing/invalid/expired/
 * disabled -> `401 not_authenticated`); an idle check against the **pre-bump**
 * `last_used_at` (T-130/R1); and, on a mutating method (`POST`/`PATCH`/`PUT`/
 * `DELETE`), `Content-Type: application/json` (T-133b/R5), an `Origin`/
 * `Referer` check (R3), and a constant-time `X-CSRF-Token` recompute (T-133/R4,
 * miss -> `403 csrf_failed`). The resolved `control_set` comes **only** from
 * the session, never the peer, and `X-Forwarded-For` is never read (T-143/R15).
 *
 * Lifetime: **co-owns** its @ref AdminAuthService, clock and (optional) audit
 * sink through `std::shared_ptr`, so none of them can be destroyed while this
 * middleware (or the router that holds it) is alive — there is no external
 * "must outlive" contract. Holds copies of the small config values it needs so
 * it does not depend on `ServerConfig` lifetime.
 */
class AdminSessionMiddleware
{
public:
    /**
     * @brief Takes shared ownership of the auth service and clock and copies
     * the relevant config.
     * @param auth The transport-auth service; co-owned, must be non-null.
     * @param admin The admin config block (csrf key, idle/absolute windows,
     * bind address/port); copied into the middleware.
     * @param clock The clock used for idle/absolute-expiry "now" (threat model
     * T-130); defaults to the process-wide `SystemClock`. Inject a shared
     * `ManualClock` in tests. Co-owned, must be non-null.
     * @throws std::invalid_argument when @p auth or @p clock is null.
     */
    AdminSessionMiddleware(std::shared_ptr<AdminAuthService> auth,
                           const AdminConfig& admin,
                           std::shared_ptr<const IClock> clock = defaultAdminClockPtr());

    /**
     * @brief Enables rate-bounded `permission_denied` auditing of refused
     * requests into the unified trail (ADR 0004 §8, threat model R16/C7).
     *
     * Optional and off until called. When set, every deny path (bad Host,
     * missing/expired/idle session, content-type/Origin refusal, `csrf_failed`)
     * records a `permission_denied` row carrying the fixed deny reason in
     * `result`/`metadata_json` (no attacker free text) and a hashed peer
     * (`source_ip_hash`, never the raw IP). Rows are bounded to at most one per
     * `(peer-hash, reason)` per login-rate window so an unauthenticated flood
     * cannot grow the table.
     * @param sink The persistent audit sink; co-owned. A null @p sink disables
     * deny auditing.
     * @param ip_hash_salt HMAC salt for the peer hash; a secret, never logged.
     * Hashing is skipped when empty.
     */
    void setAuditTrail(std::shared_ptr<PersistentAuditSink> sink, std::string ip_hash_salt);

    /**
     * @brief Authorizes one request, producing a caller or a short-circuit
     * error.
     *
     * Does not render a response; the router wrapper renders @ref
     * AdminAuthDecision via `makeApiErrorResponse` on failure, or invokes the
     * inner handler with @ref AdminAuthDecision::caller on success. On success
     * it bumps the session's activity (resetting the idle window).
     * @param req The incoming admin request (headers read: `Host`, `Cookie`,
     * `X-CSRF-Token`, `Origin`, `Referer`, `Content-Type`).
     * @param peer The TCP peer address, used only for the audit seam; never an
     * authorization input (T-143/R15).
     * @param is_tls `true` when the admin connection is TLS.
     * @return An @ref AdminAuthDecision.
     */
    [[nodiscard]] AdminAuthDecision authorize(const http::BeastRequest& req,
                                              const std::optional<boost::asio::ip::address>& peer,
                                              bool is_tls) const;

    /**
     * @brief Extracts the `admin_session` cookie value from a request.
     *
     * Parses the `Cookie` header for the `admin_session` pair. Exposed for the
     * auth endpoints (logout) and tests.
     * @param req The incoming request.
     * @return The raw token value, or an empty string when the cookie is
     * absent.
     */
    static std::string sessionCookie(const http::BeastRequest& req);

private:
    ///< Transport-auth service; co-owned, never null.
    std::shared_ptr<AdminAuthService> auth_;

    ///< The admin config (csrf key, idle/absolute windows, host/port); copied.
    AdminConfig admin_;

    ///< Clock for idle/absolute "now"; co-owned, never null.
    std::shared_ptr<const IClock> clock_;

    ///< Optional persistent audit sink for `permission_denied` rows; null
    ///< disables deny auditing. Co-owned when set.
    std::shared_ptr<PersistentAuditSink> audit_sink_;

    ///< HMAC salt for the deny-row `source_ip_hash`; a secret, never logged.
    ///< Empty disables peer hashing.
    std::string ip_hash_salt_;
};

/**
 * @brief Whether an HTTP method mutates state and so requires CSRF/content-type
 * defences.
 * @param method The request verb.
 * @return `true` for `POST`/`PATCH`/`PUT`/`DELETE`; `false` otherwise.
 */
bool isMutatingMethod(boost::beast::http::verb method);

/**
 * @brief Whether a `host:port` authority is an allowed admin origin.
 *
 * The strict allowlist (DNS-rebinding defence, threat model T-132/R3): the
 * loopback authorities (`127.0.0.1:port`, `[::1]:port`, `localhost:port`) plus
 * the configured bind address with the admin port. Shared by the middleware
 * (`Host`/`Origin`) and the login endpoint (`Host`).
 * @param admin The admin config (bind address + port).
 * @param authority A lowercase `host:port` authority (empty never matches).
 * @return `true` when @p authority is in the allowlist.
 */
bool isAllowedAdminAuthority(const AdminConfig& admin, const std::string& authority);

}  // namespace url_shortener::admin