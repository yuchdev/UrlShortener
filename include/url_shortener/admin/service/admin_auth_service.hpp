#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "url_shortener/security/control_set.hpp"

class AuthBrokerService;
class IRateLimiter;

namespace url_shortener
{
namespace admin
{

class PersistentAuditSink;

/**
 * @brief The derived UI-permission hint list for a role (ADR 0004 §5).
 *
 * `permissions[]` is a **UI hint** for the SPA's `PermissionGate`, computed
 * from the role; it is **not** a backend authorization axis (the registry
 * authorizes solely on the `ControlSet` via `AccessGuard`). Both roles share
 * the read set; `Admin` additionally holds the write and user-management hints.
 *
 * @param role The session's control set.
 * @return The documented UI-permission strings for @p role, in a stable order.
 */
std::vector<std::string> permissionsForRole(ControlSet role);

/**
 * @brief The admin-API role label for a control set (ADR 0004 §5).
 *
 * The admin console exposes roles as `admin` | `read-only` (where `read-only`
 * is `ControlSet::User`), distinct from the storage/DB label produced by
 * `security::toString` (`admin` | `user`). This mapping lives only in the admin
 * layer; it does **not** change `security::toString` or the DB
 * `control_set IN ('admin','user')` CHECK.
 * @param role The session's control set.
 * @return `"admin"` for `ControlSet::Admin`, `"read-only"` for
 * `ControlSet::User`.
 */
std::string adminRoleString(ControlSet role);

/**
 * @brief Outcome of a throttled admin login attempt.
 *
 * At most one of @ref ok / @ref rate_limited / @ref busy is set. On @ref ok the
 * caller mints the session cookie from @ref raw_token and returns the identity;
 * otherwise it renders an indistinguishable failure. @ref rate_limited is a
 * distinct, pre-credential refusal (`429`) that reveals nothing about whether
 * the username exists. @ref busy is a pre-credential refusal (`503`) used when
 * the throttle bookkeeping itself could not be recorded, so the attempt is
 * refused without a credential check (close-review R2-L3; see @ref
 * AdminAuthService::login).
 */
struct LoginOutcome
{
    ///< `true` when credentials verified and a session was created.
    bool ok = false;

    ///< `true` when the attempt was refused by the throttle before any
    ///< credential check (threat model T-136/R8); @ref ok is then `false`.
    bool rate_limited = false;

    ///< `true` when the login throttle backend could not record the attempt
    ///< (a non-`none`, non-over-limit `RateLimitError`), so the attempt is
    ///< refused fail-closed BEFORE any credential check (close-review R2-L3).
    ///< @ref ok is then `false` and no session is issued; the transport renders
    ///< a fixed `503 busy` identical whether or not the password was correct,
    ///< so lock/backend contention can never make brute force cheaper (no free,
    ///< uncounted guess and no credential-validity oracle).
    bool busy = false;

    ///< Freshly minted raw 64-hex session token, populated only when @ref ok.
    ///< Handed straight to the `Set-Cookie` writer; it must NEVER enter a
    ///< `CommandRequest`/`CommandResult`/`AuditRecord`/log (ADR 0004 §2).
    std::string raw_token;

    ///< Authenticated username, populated only when @ref ok (diagnostic only).
    std::string username;

    ///< Opaque session id for CSRF derivation, populated only when @ref ok.
    std::string session_id;

    ///< Authenticated role, populated only when @ref ok.
    ControlSet role = ControlSet::User;
};

/**
 * @brief Pre-bump view of a validated admin session for the middleware.
 *
 * Carries the identity plus the *pre-bump* `last_used_at` the middleware needs
 * to enforce idle timeout (threat model T-130). Populated only when @ref
 * active.
 */
struct SessionView
{
    ///< `true` when the token mapped to an active session owned by an active
    ///< user; `false` for a missing/expired/revoked token or disabled user.
    bool active = false;

    ///< Authenticated username (diagnostic only), populated when @ref active.
    std::string username;

    ///< Opaque session id for CSRF derivation, populated when @ref active.
    std::string session_id;

    ///< Authenticated role (the sole authorization input), when @ref active.
    ControlSet role = ControlSet::User;

    ///< Pre-bump last-activity timestamp as epoch seconds; `-1` when the
    ///< session has never been used (absent `last_used_at`), in which case the
    ///< middleware measures idle from session creation. Populated when
    ///< @ref active.
    long long last_used_at_epoch = -1;

    ///< Session creation time as epoch seconds; used as the idle baseline when
    ///< @ref last_used_at_epoch is `-1`. Populated when @ref active.
    long long created_at_epoch = 0;
};

/**
 * @brief The thin transport-auth service over `AuthBrokerService`.
 *
 * Adds **no** credential logic (verification, hashing, token minting, and
 * session persistence all stay in `AuthBrokerService`); it only adds login
 * throttling and the role->UI-permission projection, and shapes the broker's
 * results for the admin transport (ADR 0004 §2/§4).
 *
 * Lifetime: borrows @ref AuthBrokerService and the login @ref IRateLimiter by
 * reference; in production both are owned by the same @ref AdminStack that
 * owns this service, declared before it (so they are destroyed after it). The
 * optional audit sink is co-owned (`std::shared_ptr`). Instances are held by
 * `std::shared_ptr` so the HTTP layer can co-own the service.
 */
class AdminAuthService
{
public:
    /**
     * @brief Stores references to collaborators; starts no background work.
     * @param broker The credential/session broker; must outlive this object.
     * @param login_limiter Throttle keyed per `(peer, username)` and per peer;
     * must outlive this object.
     * @param login_rate_limit Max attempts per window before `429` (no
     * credential check); `0` disables the throttle.
     * @param login_rate_window_seconds Fixed-window length in seconds.
     */
    AdminAuthService(AuthBrokerService& broker,
                     IRateLimiter& login_limiter,
                     std::uint64_t login_rate_limit,
                     std::uint32_t login_rate_window_seconds);

    /**
     * @brief Enables transport auth auditing into the unified `admin_audit_log`
     * trail (ADR 0004 §8, threat model R16).
     *
     * Optional and off until called. When set, @ref login records a
     * `login.success`/`login.failure` row (with `source_ip_hash` = HMAC of the
     * peer via @p ip_hash_salt, **never** the raw IP) through @p sink. Auditing
     * is best-effort: a write failure is counted inside the sink and never
     * fails the login.
     * @param sink The persistent audit sink; co-owned. A null @p sink disables
     * transport auditing.
     * @param ip_hash_salt HMAC salt for hashing the peer address; a secret
     * (never logged). Hashing is skipped when empty.
     */
    void setAuditTrail(std::shared_ptr<PersistentAuditSink> sink, std::string ip_hash_salt);

    /**
     * @brief Throttled login: `verifyPassword` + `createSession`.
     *
     * Checks the per-`(peer,username)` and global per-peer throttle first; over
     * the limit returns @ref LoginOutcome::rate_limited with no credential
     * check (threat model T-136/R8). If the throttle backend could not record
     * the attempt (any non-`none` `RateLimitError`) the attempt is refused
     * fail-closed with @ref LoginOutcome::busy, again before any credential
     * check, so lock/backend contention can never make brute force cheaper
     * (close-review R2-L3). On a verified login returns @ref LoginOutcome::ok
     * with a freshly minted raw token (the server never reads an incoming
     * cookie on this path, T-134/R6). On a failed login returns an
     * indistinguishable non-ok outcome. Never logs the password or raw token.
     * @param peer Opaque peer label (e.g. a hashed/coarse address) used only as
     * a throttle-key dimension; never an authorization input.
     * @param username The submitted username.
     * @param password The submitted password; never stored or logged.
     * @return The @ref LoginOutcome.
     */
    LoginOutcome login(const std::string& peer,
                       const std::string& username,
                       const std::string& password);

    /**
     * @brief Revokes the session for @p raw_token (logout) and, when the audit
     * trail is enabled, records a `logout` event (ADR 0004 §8, R16/C7).
     * @param raw_token The raw session token from the cleared cookie; never
     * logged.
     * @param peer Raw peer label (e.g. an IP string) for the audit
     * `source_ip_hash` (HMAC'd, never stored raw); empty skips the hash. Never
     * an authorization input.
     * @param username The logged-out username for the audit `console_user`
     * (diagnostic only); empty when unknown.
     */
    void logout(const std::string& raw_token,
                const std::string& peer = {},
                const std::string& username = {});

    /**
     * @brief Validates a session without bumping activity, for the middleware.
     *
     * Wraps `AuthBrokerService::introspectTokenNoBump`, so @ref
     * SessionView::last_used_at_epoch is the pre-bump value the middleware
     * needs for the idle check (T-130).
     * @param raw_token The raw session token from the cookie; never logged.
     * @return A @ref SessionView; `active == false` when the token is
     * invalid/expired/revoked or the user is disabled.
     */
    SessionView introspect(const std::string& raw_token);

    /**
     * @brief Records activity on a session after a passed idle check.
     * @param raw_token The raw session token; never logged.
     */
    void touch(const std::string& raw_token);

private:
    ///< Credential/session broker; not owned, must outlive this object.
    AuthBrokerService& broker_;

    ///< Login throttle; not owned, must outlive this object.
    IRateLimiter& login_limiter_;

    ///< Per-window attempt cap; `0` disables the throttle.
    std::uint64_t login_rate_limit_;

    ///< Fixed-window length in seconds for the login throttle.
    std::uint32_t login_rate_window_seconds_;

    ///< Optional transport-audit sink; null disables login auditing. Co-owned.
    std::shared_ptr<PersistentAuditSink> audit_sink_;

    ///< HMAC salt for hashing the peer into `source_ip_hash`; a secret, never
    ///< logged. Empty disables peer hashing (no `source_ip_hash` recorded).
    std::string ip_hash_salt_;
};

}  // namespace admin
}  // namespace url_shortener
