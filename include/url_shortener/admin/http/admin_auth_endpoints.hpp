#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <boost/asio/ip/address.hpp>

#include "url_shortener/admin/http/admin_session_middleware.hpp"
#include "url_shortener/commands/json_scan.hpp"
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

/**
 * @brief Re-emits a command result object with a top-level `csrf_token` member
 * appended, brace-aware so nested JSON can never be corrupted (ADR 0004 §2).
 *
 * The `auth.me` command result is a trusted `{...}` object, but it may contain
 * nested objects/arrays or string values that themselves contain `}`. Rather
 * than splice before "the last `}`" (which such content would break), this
 * scans the object with the sanctioned command tokenizer
 * (`commands::scan_object`) and rebuilds it member-by-member — each key
 * re-encoded, each value copied as its exact raw source text — then appends
 * `csrf_token` as a new top-level member. Any pre-existing `csrf_token` member
 * is dropped so the supplied value is the only one emitted.
 *
 * @param result_json The command result body; expected to be exactly one JSON
 * object. Treated as trusted-but-structurally-untrusted input.
 * @param csrf_token The derived CSRF token to add at top level.
 * @return The reconstructed object with `csrf_token` at top level, or
 * `std::nullopt` when @p result_json is not a well-formed single JSON object.
 */
std::optional<std::string> injectCsrfToken(const std::string& result_json, const std::string& csrf_token);

/**
 * @brief Decodes a top-level string field from a JSON login body using the
 * command-layer tokenizer, matching how command arguments are decoded.
 *
 * The admin login endpoint must interpret `{username,password}` byte-for-byte
 * the way `user.create` / `user.reset_password` / `admin-create-first-admin`
 * interpret the stored password, otherwise a credential containing a JSON
 * escape (`\t`, `\n`, `\u0001`, `A`, `\"`, `\\`, a non-ASCII `\uXXXX`, or a
 * surrogate pair) is accepted at creation but can never log in. This decodes
 * with `commands::scan_object` + `commands::decode_json_string`, exactly as
 * `commands::ArgsView::get_string` does. Duplicate top-level keys are rejected
 * (the scanner's `duplicate_key`), yielding `std::nullopt`.
 *
 * @param body The raw request body (untrusted; never logged).
 * @param key The top-level member name to decode (`"username"`/`"password"`).
 * @param limits Byte/depth/member caps for the scan; defaults mirror the
 * server's request-hardening limits.
 * @return The decoded UTF-8 value (which may contain an embedded NUL if the
 * token held `\u0000`); `std::nullopt` when @p body is not a single well-formed
 * JSON object, the member is absent or not a JSON string, the body violates a
 * scan limit, a top-level key is duplicated, or the string contains an invalid
 * escape / lone surrogate / is unterminated.
 */
std::optional<std::string> decodeLoginStringField(std::string_view body,
                                                  std::string_view key,
                                                  const commands::scan_limits& limits = {});

/**
 * @brief The transport-auth endpoints of the admin listener (ADR 0004 §4).
 *
 * `auth.login`/`auth.logout` are **transport** endpoints, not registry commands
 * (they carry the raw session token, which must never enter a
 * `CommandRequest`/`CommandResult`/`AuditRecord`/log); `auth.me` **is** a
 * registry command (carries no secret), executed here as the session caller and
 * augmented with the derived `csrf_token`.
 *
 * Lifetime: **co-owns** the auth service and the command registry through
 * `std::shared_ptr`, so neither can be destroyed while this object (or the
 * router holding it) is alive; there is no external "must outlive" contract.
 * Copies the admin config.
 */
class AdminAuthEndpoints
{
public:
    /**
     * @brief Takes shared ownership of the collaborators and copies the admin
     * config.
     * @param auth The transport-auth service; co-owned, must be non-null.
     * @param registry The one command registry (for `auth.me`); co-owned, must
     * be non-null. Pass a handle that keeps the registry's owning runtime
     * alive (see `composition::shareRegistry`).
     * @param admin The admin config (cookie attributes, csrf key); copied.
     * @throws std::invalid_argument when @p auth or @p registry is null.
     */
    AdminAuthEndpoints(std::shared_ptr<AdminAuthService> auth,
                       std::shared_ptr<commands::CommandRegistry> registry,
                       const AdminConfig& admin);

    /**
     * @brief `POST /admin/api/v1/auth/login` (session-exempt).
     *
     * Enforces `Host` allowlist (R3) and `Content-Type: application/json` (R5,
     * including on login as defence in depth), parses `{username,password}`,
     * throttles per `(peer,username)`+peer (R8), and on success mints a fresh
     * session (never reading an incoming cookie, R6), sets the `admin_session`
     * cookie, and returns `200 {username, role, permissions[], csrf_token}`
     * with no token in the body. Over-limit -> `429 rate_limited`; bad
     * credentials -> `401 not_authenticated` (indistinguishable). The password
     * and raw token are never logged.
     * @param req The incoming request.
     * @param config Server config for the response helpers.
     * @param is_tls `true` on a TLS admin connection (sets the cookie `Secure`
     * flag).
     * @param peer The TCP peer, used only as a throttle-key dimension.
     * @return The login response.
     */
    [[nodiscard]] http::BeastResponse login(const http::BeastRequest& req,
                                            const ServerConfig& config,
                                            bool is_tls,
                                            const std::optional<boost::asio::ip::address>& peer) const;

    /**
     * @brief `POST /admin/api/v1/auth/logout` (session + CSRF required).
     *
     * Revokes the session for the cookie token and clears the cookie; `204`.
     * The session and CSRF were already validated by the middleware, whose
     * @p decision carries the raw token.
     * @param req The incoming request.
     * @param config Server config for the response helpers.
     * @param is_tls `true` on a TLS admin connection.
     * @param decision The authorized middleware decision (carries the raw token
     * and the session caller's username).
     * @param peer The TCP peer, used only for the audit `source_ip_hash`
     * HMAC (Hash-based Message Authentication Code), never stored raw; never an authorization input.
     * @return A `204` response clearing the cookie.
     */
    [[nodiscard]] http::BeastResponse logout(const http::BeastRequest& req,
                                             const ServerConfig& config,
                                             bool is_tls,
                                             const AdminAuthDecision& decision,
                                             const std::optional<boost::asio::ip::address>& peer) const;

    /**
     * @brief `GET /admin/api/v1/auth/me` (session required).
     *
     * Executes the `auth.me` command as @p decision's caller and augments the
     * result with the derived `csrf_token`:
     * `200 {username, role, permissions[], csrf_token}`.
     * @param req The incoming request.
     * @param config Server config for the response helpers.
     * @param is_tls `true` on a TLS admin connection.
     * @param decision The authorized middleware decision (carries the caller
     * and csrf token).
     * @return The `auth.me` response.
     */
    [[nodiscard]] http::BeastResponse me(const http::BeastRequest& req,
                                         const ServerConfig& config,
                                         bool is_tls,
                                         const AdminAuthDecision& decision) const;

private:
    ///< Transport-auth service; co-owned, never null.
    std::shared_ptr<AdminAuthService> _auth;

    ///< The one command registry (for `auth.me`); co-owned, never null.
    std::shared_ptr<commands::CommandRegistry> _registry;

    ///< Admin config (cookie attributes, csrf key); copied.
    AdminConfig _admin;
};

}  // namespace admin
}  // namespace url_shortener
