#pragma once

#include <string>

namespace url_shortener
{
namespace admin
{

/**
 * @brief Minimum accepted length, in bytes, of the admin CSRF HMAC key.
 *
 * A short or empty key makes the derived synchronizer token forgeable
 * (threat model 0002-01.0 T-133/R4); callers must fail closed at startup when
 * the configured `URL_SHORTENER_ADMIN_CSRF_KEY` is shorter than this.
 */
constexpr std::size_t k_min_csrf_key_bytes = 32;

/**
 * @brief Derives the CSRF synchronizer token for a session.
 *
 * Computes `hex(HMAC-SHA256(key, session_id))`. The token is stateless and
 * recomputable per request from the (cleartext-stored) session id, so it
 * requires no `auth_sessions` schema change (ADR 0004 §2). It is delivered to
 * the SPA in the `auth.me` response body and echoed back in `X-CSRF-Token` on
 * mutating requests; the `HttpOnly` session cookie itself is unreadable by JS.
 *
 * @param key The admin CSRF HMAC key (`AdminConfig::csrf_key`); treat as a
 * secret. An empty key yields an empty token (the caller must reject a
 * short/empty key at startup; see @ref k_min_csrf_key_bytes).
 * @param session_id The opaque `AuthSession::id` to bind the token to.
 * @return The lowercase hex-encoded HMAC-SHA256 digest (64 hex chars) when
 * @p key is non-empty; an empty string when @p key is empty.
 */
std::string deriveCsrfToken(const std::string& key,
                            const std::string& session_id);

/**
 * @brief Verifies a presented CSRF token against the expected value in
 * constant time.
 *
 * Recomputes the expected token with @ref deriveCsrfToken and compares it to
 * @p presented using a length-independent, constant-time primitive
 * (`CRYPTO_memcmp`), so a mismatch never leaks the expected MAC byte-by-byte
 * (threat model T-133/R4, CWE-208). Never trusts a client-echoed "expected"
 * value: only the recomputed HMAC is authoritative.
 *
 * @param key The admin CSRF HMAC key; treat as a secret.
 * @param session_id The session id the token must be bound to.
 * @param presented The token value from the request `X-CSRF-Token` header.
 * @return `true` only when @p key is non-empty, @p presented is exactly the
 * freshly recomputed token, and the two are byte-for-byte equal; `false` for
 * an empty key, an empty/short/wrong token, or any length mismatch (fail
 * closed).
 */
bool verifyCsrfToken(const std::string& key,
                     const std::string& session_id,
                     const std::string& presented);

}  // namespace admin
}  // namespace url_shortener
