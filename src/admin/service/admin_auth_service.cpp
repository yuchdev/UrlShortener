#include <chrono>
#include <utility>

#include "url_shortener/admin/service/admin_auth_service.hpp"

#include "url_shortener/admin/http/admin_http_util.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/analytics/client_id_hasher.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/i_rate_limiter.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

/**
 * @brief The outcome of one login-throttle check on a single key.
 *
 * Unlike the generic fail-open rate-limiter convention, the LOGIN throttle
 * distinguishes a backend/precondition error from a genuine over-limit so the
 * caller can fail CLOSED on the former (close-review R2-L3): a login attempt
 * whose throttle bookkeeping could not be recorded must be refused, never
 * admitted as an uncounted free guess that then returns a credential-validity
 * signal.
 */
enum class LoginThrottleOutcome
{
    ///< Under the limit and the attempt was recorded: proceed to the credential
    ///< check.
    admit,

    ///< Genuine over-limit (a `none`-error deny): refuse with `429` before any
    ///< credential check.
    over_limit,

    ///< The limiter reported a non-`none` precondition/backend error, so the
    ///< attempt could NOT be counted: refuse fail-closed with `503` before any
    ///< credential check.
    backend_error
};

/**
 * @brief Checks the login throttle on one key, distinguishing a recorded
 * admit, a genuine over-limit, and an un-recordable backend error.
 *
 * @param limiter The throttle port.
 * @param key The namespaced throttle key.
 * @param limit Max attempts per window.
 * @param window_seconds Fixed-window length.
 * @return @ref LoginThrottleOutcome::admit when under the limit and recorded;
 * @ref LoginThrottleOutcome::over_limit on a genuine over-limit (no error);
 * @ref LoginThrottleOutcome::backend_error when `Allow` set any non-`none`
 * `RateLimitError` (the attempt was not reliably counted).
 */
LoginThrottleOutcome check_login_throttle(IRateLimiter& limiter,
                                          const std::string& key,
                                          std::uint64_t limit,
                                          std::uint32_t window_seconds)
{
    RateLimitError error = RateLimitError::none;
    const RateLimitDecision decision =
        limiter.Allow(key, limit, std::chrono::seconds(window_seconds), &error);
    if (error != RateLimitError::none) {
        // Could not record the attempt. Fail CLOSED for login (not the generic
        // fail-open), so a backend/lock error never yields a free uncounted
        // guess with a credential-validity signal (close-review R2-L3).
        return LoginThrottleOutcome::backend_error;
    }
    if (!decision.allowed) {
        return LoginThrottleOutcome::over_limit;  // genuine over-limit
    }
    return LoginThrottleOutcome::admit;
}

}  // namespace

std::string adminRoleString(ControlSet role)
{
    // Admin-API role vocabulary (ADR 0004 §5), distinct from
    // security::toString.
    return role == ControlSet::Admin ? "admin" : "read-only";
}

std::vector<std::string> permissionsForRole(ControlSet role)
{
    // Documented UI-permission hint set (ADR 0004 §5, amended 2026-12-03).
    // Order is stable so the SPA and the conformance corpus see a deterministic
    // array. The read-only (`User`) role gets exactly the hints §5 maps to the
    // registry `read` permission; everything the §5 table marks Admin-only —
    // the identity overlays
    // (`visitor_profiles:read`/`fingerprints:read`/`ips:read`, whose
    // `:read` labels are UI-facing but gate a `write`/Admin surface),
    // `url_pairs:write`, `exports:create_raw`, `console_users:manage`, and the
    // now Admin-only `audit_log:read` (Task 07.0, T-192) — is appended only for
    // Admins.
    std::vector<std::string> perms = {"analytics:read",
                                      "url_pairs:read",
                                      "settings:read",
                                      "exports:create_aggregate"};
    if (role == ControlSet::Admin) {
        perms.push_back("url_pairs:write");
        perms.push_back("visitor_profiles:read");
        perms.push_back("fingerprints:read");
        perms.push_back("ips:read");
        perms.push_back("exports:create_raw");
        perms.push_back("console_users:manage");
        perms.push_back("audit_log:read");
    }
    return perms;
}

AdminAuthService::AdminAuthService(AuthBrokerService& broker,
                                   IRateLimiter& login_limiter,
                                   std::uint64_t login_rate_limit,
                                   std::uint32_t login_rate_window_seconds)
    : broker_(broker)
    , login_limiter_(login_limiter)
    , login_rate_limit_(login_rate_limit)
    , login_rate_window_seconds_(login_rate_window_seconds)
{
}

void AdminAuthService::setAuditTrail(PersistentAuditSink& sink,
                                     std::string ip_hash_salt)
{
    audit_sink_ = &sink;
    ip_hash_salt_ = std::move(ip_hash_salt);
}

namespace
{

/**
 * @brief HMAC of a peer label, or empty when hashing is disabled/not possible.
 * @param peer Raw peer label (e.g. an IP string).
 * @param salt HMAC salt; empty skips the hash.
 * @return The hex HMAC, or empty.
 */
std::string hash_peer(const std::string& peer, const std::string& salt)
{
    if (salt.empty() || peer.empty()) {
        return {};
    }
    analytics::ClientIdHashConfig cfg;
    cfg.salt = salt;
    return analytics::ClientIdHasher::Hash(peer, cfg, nullptr);
}

/**
 * @brief Builds a transport auth audit row with a hashed peer (never the raw
 * IP).
 * @param peer Raw peer label; hashed via @p salt.
 * @param username `console_user` (diagnostic; not a secret); may be empty.
 * @param salt HMAC salt for the peer hash; empty skips the hash.
 * @param action The event name (`login.success`/`login.failure`/
 * `login.throttled`/`logout`).
 * @param result The outcome (`success`/`failure`/`rate_limited`).
 * @return The populated audit record (occurred_at stamped to now).
 */
storage::AdminAuditRecord make_event_record(const std::string& peer,
                                            const std::string& username,
                                            const std::string& salt,
                                            const std::string& action,
                                            const std::string& result)
{
    storage::AdminAuditRecord row;
    row.occurred_at = std::chrono::duration_cast<std::chrono::seconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
    row.console_user = username;
    row.transport = "admin";
    row.action = action;
    row.target_type = "session";
    row.result = result;
    const std::string hash = hash_peer(peer, salt);
    if (!hash.empty()) {
        row.source_ip_hash = hash;
    }
    return row;
}

}  // namespace

LoginOutcome AdminAuthService::login(const std::string& peer,
                                     const std::string& username,
                                     const std::string& password)
{
    LoginOutcome outcome;

    if (login_rate_limit_ > 0) {
        // Two dimensions (threat model T-136/R8): the per-(peer,username)
        // counter bounds targeted guessing, and the global per-peer counter
        // bounds a password spray that rotates usernames. Either over-limit
        // refuses with 429 BEFORE any credential check, so the throttle reveals
        // nothing about whether a username exists.
        const std::string per_user_key = "admin_login:" + peer + ":" + username;
        const std::string per_peer_key = "admin_login_peer:" + peer;
        const LoginThrottleOutcome user_tc =
            check_login_throttle(login_limiter_,
                                 per_user_key,
                                 login_rate_limit_,
                                 login_rate_window_seconds_);
        const LoginThrottleOutcome peer_tc =
            check_login_throttle(login_limiter_,
                                 per_peer_key,
                                 login_rate_limit_,
                                 login_rate_window_seconds_);

        // Fail CLOSED when either dimension's bookkeeping could not be recorded
        // (close-review R2-L3): refuse with `busy` BEFORE any credential check,
        // so lock/backend contention cannot turn this attempt into a free,
        // uncounted guess that returns a credential-validity signal. No session
        // is issued and the transport renders the same `503` whether or not the
        // password was correct (the credential check never runs). No audit row
        // is written here: the audit append shares the contended store, and a
        // best-effort attempt would add no signal.
        if (user_tc == LoginThrottleOutcome::backend_error
            || peer_tc == LoginThrottleOutcome::backend_error)
        {
            outcome.busy = true;
            return outcome;
        }
        if (user_tc == LoginThrottleOutcome::over_limit
            || peer_tc == LoginThrottleOutcome::over_limit)
        {
            outcome.rate_limited = true;
            if (audit_sink_ != nullptr) {
                // Username-free, and bounded to at most one row per peer per
                // throttle window so a spray cannot flood the trail (T-144).
                const std::string peer_hash = hash_peer(peer, ip_hash_salt_);
                storage::AdminAuditRecord row =
                    make_event_record(peer,
                                      std::string(),
                                      ip_hash_salt_,
                                      "login.throttled",
                                      "rate_limited");
                // One shared dedup-key construction with the middleware: prefer
                // the hashed peer, fall back to the raw peer when hashing is
                // disabled (empty salt), so a spray is still bounded per peer.
                audit_sink_->recordTransportEventBounded(
                    row,
                    boundedAuditDedupKey(
                        "login.throttled", peer_hash, peer, {}),
                    static_cast<std::int64_t>(login_rate_window_seconds_));
            }
            return outcome;
        }
    }

    // Login ALWAYS mints a fresh session server-side (createSession generates a
    // new random session id + token); the server never reads an incoming cookie
    // on this path, so session fixation is impossible (threat model T-134/R6).
    CreateSessionResult created = broker_.createSession(username, password);
    if (!created.ok || !created.session || !created.user) {
        if (audit_sink_ != nullptr) {
            audit_sink_->recordTransportEvent(make_event_record(
                peer, username, ip_hash_salt_, "login.failure", "failure"));
        }
        return outcome;  // indistinguishable failure (ok == false)
    }

    outcome.ok = true;
    outcome.raw_token = created.rawToken;
    outcome.username = created.user->username;
    outcome.session_id = created.session->id;
    outcome.role = created.user->controlSet;
    if (audit_sink_ != nullptr) {
        audit_sink_->recordTransportEvent(make_event_record(
            peer, outcome.username, ip_hash_salt_, "login.success", "success"));
    }
    return outcome;
}

void AdminAuthService::logout(const std::string& raw_token,
                              const std::string& peer,
                              const std::string& username)
{
    broker_.revokeToken(raw_token);
    if (audit_sink_ != nullptr) {
        // Logout is authenticated (one per session), so it is not rate-bounded.
        audit_sink_->recordTransportEvent(make_event_record(
            peer, username, ip_hash_salt_, "logout", "success"));
    }
}

SessionView AdminAuthService::introspect(const std::string& raw_token)
{
    SessionView view;
    const IntrospectResult result = broker_.introspectTokenNoBump(raw_token);
    if (!result.active || !result.session || !result.user) {
        return view;  // active == false
    }
    view.active = true;
    view.username = result.user->username;
    view.session_id = result.session->id;
    view.role = result.user->controlSet;
    view.created_at_epoch = detail::to_epoch(result.session->createdAt);
    view.last_used_at_epoch = result.session->lastUsedAt
        ? detail::to_epoch(*result.session->lastUsedAt)
        : -1;
    return view;
}

void AdminAuthService::touch(const std::string& raw_token)
{
    broker_.touchSession(raw_token);
}

}  // namespace admin
}  // namespace url_shortener
