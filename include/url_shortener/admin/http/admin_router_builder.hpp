#pragma once

#include <memory>
#include <optional>
#include <string>

#include <boost/asio/ip/address.hpp>

#include "url_shortener/admin/http/admin_auth_endpoints.hpp"
#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/http/admin_session_middleware.hpp"
#include "url_shortener/admin/http/admin_static_assets.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/handler_types.hpp"

namespace url_shortener
{

namespace commands
{
class CommandRegistry;
}  // namespace commands

namespace admin
{

class AdminAuthService;
class PersistentAuditSink;

/**
 * @brief Applies the base admin security headers to an API/error response
 * (threat model T-139/R11, IMPL-2).
 *
 * The single choke point for every non-static response leaving the admin
 * listener: `X-Content-Type-Options: nosniff`, `Referrer-Policy: no-referrer`,
 * `X-Frame-Options: DENY` and `Cache-Control: no-store` (auth/API JSON must
 * never be cached, framed, or content-type-sniffed). Static (SPA asset)
 * responses carry their own header set and must NOT be passed here.
 *
 * Exposed (rather than file-local) so the error responses the
 * @ref AdminHttpServer session builds OUTSIDE @ref AdminRouter::dispatch — the
 * request-hardening `414`/`413` caps and the H1 exception-boundary `503` — are
 * decorated identically to every in-dispatch response (close-review R2-N1).
 * @param[in,out] res The response to decorate.
 */
void decorateAdminApiResponse(http::BeastResponse& res);

/**
 * @brief The admin listener's request dispatcher (ADR 0004 §1).
 *
 * A self-contained, first-match-wins router for `/admin/...`. Because it is a
 * **separate acceptor with its own router**, `/admin/...` can never fall into
 * the public router's generic `/{path}` URI-store fallback; its own terminal
 * handler returns `404 not_found`, never the URI store.
 *
 * Routing (first match): `POST /admin/api/v1/auth/login` (session-exempt) ->
 * every other `/admin/api/v1/` path runs the session middleware first
 * (anonymous -> `401`), then `POST .../auth/logout` / `GET .../auth/me`, then
 * the generic command adapters (`GET /admin/api/v1/url-pairs` -> `link.list`,
 * plus the routes later tasks register), else `404` -> `/admin` + `/admin/...`
 * static SPA -> `404` terminal.
 *
 * Lifetime: owns its middleware/endpoints/static-handler by value; each of them
 * **co-owns** (`std::shared_ptr`) the `AdminAuthService`, `CommandRegistry`,
 * clock and audit sink it uses, so the router keeps its whole dependency graph
 * alive and can never dangle regardless of how the caller orders its own
 * handles. Move-only (copying is deleted, so no stray copy can extend or split
 * the graph unnoticed); movable because no member captures `this`, so it can be
 * handed to @ref AdminHttpServer by value.
 */
class AdminRouter
{
public:
    /**
     * @brief Assembles the router from its already-constructed components.
     * @param middleware The session/CSRF gate.
     * @param endpoints The transport-auth endpoints.
     * @param command_endpoints The generic route -> command adapter for the
     * session-gated list routes.
     * @param static_assets The SPA static-asset handler.
     * @param admin The admin config (host allowlist for static responses, and
     * the response-header choke point); copied.
     */
    AdminRouter(AdminSessionMiddleware middleware,
                AdminAuthEndpoints endpoints,
                AdminCommandEndpoints command_endpoints,
                AdminStaticAssetsHandler static_assets,
                const AdminConfig& admin);

    /// @brief Move-only: copying is deleted, moving is defaulted.
    AdminRouter(const AdminRouter&) = delete;
    AdminRouter& operator=(const AdminRouter&) = delete;
    AdminRouter(AdminRouter&&) = default;
    AdminRouter& operator=(AdminRouter&&) = default;
    ~AdminRouter() = default;

    /**
     * @brief Dispatches one admin request to the first matching handler.
     * @param req The incoming admin request.
     * @param config Server config, forwarded to handlers/response helpers.
     * @param is_tls `true` on a TLS admin connection.
     * @param peer The TCP peer (throttle-key dimension on login, audit seam
     * elsewhere); never an authorization input.
     * @return The handler's response, or a `404 not_found` terminal.
     */
    [[nodiscard]] http::BeastResponse dispatch(const http::BeastRequest& req,
                                               const ServerConfig& config,
                                               bool is_tls,
                                               const std::optional<boost::asio::ip::address>& peer) const;

private:
    ///< Session/CSRF gate for the protected API.
    AdminSessionMiddleware middleware_;

    ///< Transport-auth endpoints.
    AdminAuthEndpoints endpoints_;

    ///< Generic route -> command adapter for the session-gated list routes.
    AdminCommandEndpoints command_endpoints_;

    ///< SPA static-asset handler.
    AdminStaticAssetsHandler static_assets_;

    ///< Admin config (host allowlist, header choke point); copied.
    AdminConfig admin_;
};

/**
 * @brief Builds the admin @ref AdminRouter over the supplied services (ADR 0004
 * §1).
 */
class AdminRouterBuilder
{
public:
    /**
     * @brief Constructs an @ref AdminRouter wiring the session middleware, auth
     * endpoints, and static handler.
     * @param auth The transport-auth service; co-owned by the router, must be
     * non-null.
     * @param registry The one command registry; co-owned by the router, must
     * be non-null. Use `composition::shareRegistry` so the handle keeps the
     * registry's owning `CommandRuntime` alive too.
     * @param admin The admin config (csrf key, idle/absolute windows, assets
     * dir, bind address/port); copied into the components.
     * @param audit_sink Optional persistent audit sink; when non-null the
     * session middleware records rate-bounded `permission_denied` rows for
     * refused requests (ADR 0004 §8, R16). Co-owned when set.
     * @param ip_hash_salt HMAC salt for the audit `source_ip_hash`; a secret,
     * never logged. Ignored when @p audit_sink is null or empty.
     * @param clock The clock the session middleware uses for idle/absolute
     * expiry "now" (threat model T-130); defaults to the process-wide
     * `SystemClock` via @ref defaultAdminClockPtr. Inject a shared
     * `ManualClock` to drive expiry deterministically through the full router
     * in tests. Co-owned, must be non-null.
     * @return A ready @ref AdminRouter.
     * @throws std::invalid_argument when @p auth, @p registry or @p clock is
     * null.
     */
    static AdminRouter buildAdminRouter(std::shared_ptr<AdminAuthService> auth,
                                        std::shared_ptr<commands::CommandRegistry> registry,
                                        const AdminConfig& admin,
                                        std::shared_ptr<PersistentAuditSink> audit_sink = nullptr,
                                        const std::string& ip_hash_salt = {},
                                        std::shared_ptr<const IClock> clock = defaultAdminClockPtr());
};

}  // namespace admin
}  // namespace url_shortener
