#pragma once

#include <string>

#include "url_shortener/core/config.hpp"
#include "url_shortener/http/handler_types.hpp"

namespace url_shortener::admin
{

/**
 * @brief Serves the built admin SPA under `/admin` with hardened path handling
 * and security headers (ADR 0004 §1, threat model T-138/T-139).
 *
 * `GET`/`HEAD` only. The sub-path below `/admin` is percent-decoded exactly
 * once (any remaining `%` is then refused, defeating double-encoded traversal),
 * rejected if it contains a `..` segment, a NUL, a backslash, or a dotfile
 * component, made canonical with `weakly_canonical`, and re-confined to the
 * assets root *after* resolution (defeating in-root symlink escape). A resolved
 * path outside the root, or any dotfile, is `404`. Content types come from a
 * fixed extension allowlist (never sniffed). A non-asset, non-API `GET`
 * SPA-falls back to `index.html`. Fingerprinted bundles under `/admin/assets/`
 * get a long immutable cache; `index.html`/the fallback get `no-cache`. Every
 * response carries `nosniff`, `Referrer-Policy: no-referrer`, and
 * `X-Frame-Options: DENY`; HTML responses additionally carry a restrictive CSP
 * (no `unsafe-inline`). Static assets require **no** session (the login page
 * must load unauthenticated).
 *
 * Lifetime: copies the assets-dir string at construction; depends on no
 * external lifetime.
 */
class AdminStaticAssetsHandler
{
public:
    /**
     * @brief Captures the SPA asset root.
     * @param assets_dir Filesystem root of the built SPA
     * (`AdminConfig::assets_dir`); copied.
     */
    explicit AdminStaticAssetsHandler(std::string assets_dir);

    /**
     * @brief Serves the asset (or the SPA fallback) for an admin request.
     * @param req The incoming request; `method()` and `target()` drive the
     * lookup. Only `GET`/`HEAD` are served (else `405`).
     * @param config Server config, forwarded to the response helpers.
     * @param is_tls `true` on a TLS admin connection (gates HSTS in the shared
     * helper); the security headers below are set unconditionally.
     * @return `200` with the asset body and headers; `404` for a missing asset,
     * a traversal/symlink-escape/dotfile attempt, or a resolved path outside
     * the root; `405` for a non-`GET`/`HEAD` method.
     */
    [[nodiscard]] http::BeastResponse serve(const http::BeastRequest& req,
                                            const ServerConfig& config,
                                            bool is_tls) const;

private:
    ///< Filesystem root of the built SPA; copied at construction.
    std::string _assets_dir;
};

}  // namespace url_shortener::admin