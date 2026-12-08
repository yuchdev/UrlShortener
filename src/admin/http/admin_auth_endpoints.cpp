#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "url_shortener/admin/http/admin_auth_endpoints.hpp"

#include <openssl/crypto.h>

#include "url_shortener/admin/http/admin_csrf.hpp"
#include "url_shortener/admin/http/admin_http_util.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/commands/json_scan.hpp"
#include "url_shortener/core/utils.hpp"
#include "url_shortener/http/request_handlers.hpp"
#include "url_shortener/security/control_set.hpp"

namespace url_shortener
{
namespace admin
{

namespace bhttp = boost::beast::http;

namespace
{

/**
 * @brief Builds the `Set-Cookie` value for the admin session.
 *
 * `HttpOnly; SameSite=Strict; Path=/admin; Max-Age=<absolute>`, and `Secure`
 * **iff** the connection is TLS (omitted on plain-HTTP loopback, else the
 * browser would never send it to `http://127.0.0.1`; threat model T-135/R7).
 * @param raw_token The raw session token to store, or empty to clear.
 * @param admin The admin config (absolute lifetime).
 * @param is_tls `true` on a TLS admin connection.
 * @param clear `true` to emit a clearing cookie (`Max-Age=0`, empty value).
 * @return The cookie header value.
 */
std::string set_cookie_value(const std::string& raw_token,
                             const AdminConfig& admin,
                             bool is_tls,
                             bool clear)
{
    std::string out = "admin_session=";
    if (!clear) {
        out += raw_token;
    }
    out += "; HttpOnly; SameSite=Strict; Path=/admin; Max-Age=";
    out += clear ? "0" : std::to_string(admin.session_absolute_seconds);
    if (is_tls) {
        out += "; Secure";
    }
    return out;
}

/**
 * @brief Renders the identity payload `{username, role, permissions[],
 * csrf_token}`.
 * @param username Authenticated username.
 * @param role Authenticated role.
 * @param csrf_token Derived CSRF token.
 * @return The JSON body.
 */
std::string identity_json(const std::string& username,
                          ControlSet role,
                          const std::string& csrf_token)
{
    std::string out = "{\"username\":";
    out += jsonString(username);
    out += ",\"role\":";
    out += jsonString(adminRoleString(role));
    out += ",\"permissions\":[";
    bool first = true;
    for (const std::string& perm : permissionsForRole(role)) {
        if (!first) {
            out += ",";
        }
        first = false;
        out += jsonString(perm);
    }
    out += "],\"csrf_token\":";
    out += jsonString(csrf_token);
    out += "}";
    return out;
}

std::string peer_label(const std::optional<boost::asio::ip::address>& peer)
{
    return peer.has_value() ? peer->to_string() : std::string("unknown");
}

/**
 * @brief Zeroises a decoded login password in place when it goes out of scope.
 *
 * The decoded plaintext credential must never outlive the login call on any
 * return path (success, bad credentials, rate-limited, missing field), so this
 * RAII guard wipes it from memory with `OPENSSL_cleanse` in its destructor
 * (threat model T-188; the first-admin CLI and `user.*` handlers scrub the same
 * way). Wiping the *decoded* copy closes the gap the previous
 * `extractJsonStringField` path left, which returned an un-scrubbed copy.
 */
class LoginSecretScrubber
{
public:
    /**
     * @brief Captures a reference to the optional plaintext to wipe.
     * @param secret The decoded password holder; must outlive this guard.
     */
    explicit LoginSecretScrubber(std::optional<std::string>& secret)
        : secret_(secret)
    {
    }

    ~LoginSecretScrubber()
    {
        if (secret_.has_value() && !secret_->empty()) {
            OPENSSL_cleanse(&(*secret_)[0], secret_->size());
        }
    }

    LoginSecretScrubber(const LoginSecretScrubber&) = delete;
    LoginSecretScrubber& operator=(const LoginSecretScrubber&) = delete;

private:
    ///< The decoded password holder; borrowed, not owned.
    std::optional<std::string>& secret_;
};

}  // namespace

std::optional<std::string> decodeLoginStringField(
    std::string_view body,
    std::string_view key,
    const commands::scan_limits& limits)
{
    // Decode exactly as the command layer decodes a string argument
    // (commands::ArgsView::get_string -> decode_json_string), so a credential
    // that user.create / user.reset_password / admin-create-first-admin accept
    // logs in byte for byte. The previous extractJsonStringField path returned
    // the raw escape text (`\t`, `A`, ...) undecoded, which never matched
    // the stored hash. scan_object also rejects duplicate top-level keys.
    const commands::scan_result scanned = commands::scan_object(body, limits);
    if (!scanned.ok) {
        return std::nullopt;
    }
    const commands::json_member* member =
        commands::find_member(scanned.members, key);
    if (member == nullptr || member->kind != commands::json_kind::string) {
        return std::nullopt;
    }
    // Returns std::nullopt for an invalid escape / lone surrogate /
    // unterminated string. A decoded value may contain an embedded NUL (from
    // `\u0000`); the caller decides whether to keep it (the username is passed
    // through to be audited sanitised; a NUL password simply never matches a
    // stored hash).
    return commands::decode_json_string(member->raw);
}

std::optional<std::string> injectCsrfToken(const std::string& result_json,
                                           const std::string& csrf_token)
{
    const commands::scan_result scanned = commands::scan_object(result_json);
    if (!scanned.ok) {
        return std::nullopt;
    }
    std::string out = "{";
    for (const commands::json_member& member : scanned.members) {
        // Skip any pre-existing csrf_token so the transport-authoritative value
        // is the only one emitted (defence in depth; the handler emits none).
        if (member.key == "csrf_token") {
            continue;
        }
        out += jsonString(member.key);
        out += ":";
        out += member.raw;  // exact source text of the value (never re-parsed)
        out += ",";
    }
    out += "\"csrf_token\":";
    out += jsonString(csrf_token);
    out += "}";
    return out;
}

AdminAuthEndpoints::AdminAuthEndpoints(AdminAuthService& auth,
                                       commands::CommandRegistry& registry,
                                       const AdminConfig& admin)
    : auth_(auth)
    , registry_(registry)
    , admin_(admin)
{
}

http::BeastResponse AdminAuthEndpoints::login(
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const std::optional<boost::asio::ip::address>& peer) const
{
    // Host allowlist even on the session-exempt login path (R3).
    const auto host_hdr = req[bhttp::field::host];
    std::string host(host_hdr.data(), host_hdr.size());
    for (char& c : host) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (!isAllowedAdminAuthority(admin_, host)) {
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, 401, "not_authenticated", "not authenticated");
    }

    // Content-Type: application/json on login too (defence in depth,
    // T-133b/R5): blocks a cross-site HTML form login-CSRF. Checked before
    // parsing.
    const auto content_type = req[bhttp::field::content_type];
    if (!detail::is_application_json(
            std::string_view(content_type.data(), content_type.size())))
    {
        return url_shortener::makeApiErrorResponse(
            req,
            config,
            is_tls,
            415,
            "unsupported_media_type",
            "Content-Type must be application/json");
    }

    // Parse the body with the command-layer JSON tokenizer so escapes are
    // decoded identically to the way user.create stores the password; the
    // scan byte cap mirrors the request-hardening body limit.
    const std::string& body = req.body();
    commands::scan_limits limits;
    limits.max_bytes = config.max_request_body_bytes;
    const std::optional<std::string> username =
        decodeLoginStringField(body, "username", limits);
    std::optional<std::string> password =
        decodeLoginStringField(body, "password", limits);
    // Wipe the decoded password plaintext on every return path below (T-188).
    const LoginSecretScrubber scrub(password);
    // Reject an over-long (decoded) username BEFORE any credential work, with
    // the same generic failure (bounds the attacker-controlled audit
    // `console_user` and avoids wasted PBKDF2; T-144/CWE-770). 256 is
    // comfortably above any real username and above the audit field cap.
    static constexpr std::size_t k_max_username_len = 256;
    if (username && username->size() > k_max_username_len) {
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, 401, "not_authenticated", "not authenticated");
    }
    if (!username || !password) {
        // Missing fields are an indistinguishable auth failure (no field
        // detail, R8/credential enumeration).
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, 401, "not_authenticated", "not authenticated");
    }

    const LoginOutcome outcome =
        auth_.login(peer_label(peer), *username, *password);
    if (outcome.rate_limited) {
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, 429, "rate_limited", "too many requests");
    }
    if (outcome.busy) {
        // The login throttle could not record this attempt (backend/lock
        // contention): refuse fail-closed with a fixed `503 busy`, identical
        // whether or not the password was correct — the credential check never
        // ran (close-review R2-L3). Same envelope as the admin dispatch
        // exception boundary; no `Set-Cookie`.
        return url_shortener::makeApiErrorResponse(
            req,
            config,
            is_tls,
            503,
            "busy",
            "service temporarily unavailable");
    }
    if (!outcome.ok) {
        // Credential failure: a fixed, indistinguishable `401` (ADR 0004 §2
        // "Login errors"). The code stays `not_authenticated`; the message is
        // "invalid credentials". Unknown-user, inactive-user and wrong-password
        // all reach this one branch (AuthBrokerService::verifyPassword returns
        // an indistinguishable failure), so their bodies are byte-identical
        // apart from the `request_id` the response helper propagates — no
        // credential enumeration oracle (R8).
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   401,
                                                   "not_authenticated",
                                                   "invalid credentials");
    }

    // Success: the raw token goes ONLY into the Set-Cookie header, never the
    // body (ADR 0004 §2). The body carries the identity + derived CSRF token.
    const std::string csrf =
        deriveCsrfToken(admin_.csrf_key, outcome.session_id);
    http::BeastResponse res = url_shortener::makeResponse(
        req,
        config,
        is_tls,
        200,
        identity_json(outcome.username, outcome.role, csrf),
        "application/json");
    res.set(
        bhttp::field::set_cookie,
        set_cookie_value(outcome.raw_token, admin_, is_tls, /*clear=*/false));
    res.set("X-Content-Type-Options", "nosniff");
    return res;
}

http::BeastResponse AdminAuthEndpoints::logout(
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const AdminAuthDecision& decision,
    const std::optional<boost::asio::ip::address>& peer) const
{
    // The middleware already validated the session + CSRF (logout is a mutating
    // method) and handed us the raw token and the session caller. The service
    // records the `logout` audit event with a hashed peer (ADR 0004 §8).
    auth_.logout(
        decision.raw_token, peer_label(peer), decision.caller.principal);
    http::BeastResponse res =
        url_shortener::makeResponse(req, config, is_tls, 204, "", "");
    res.set(bhttp::field::set_cookie,
            set_cookie_value("", admin_, is_tls, /*clear=*/true));
    res.set("X-Content-Type-Options", "nosniff");
    return res;
}

http::BeastResponse AdminAuthEndpoints::me(
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const AdminAuthDecision& decision) const
{
    // Execute auth.me as the session caller (it carries no secret), then
    // augment with the derived CSRF token the SPA needs for later mutations.
    commands::CommandRequest request;
    request.v = 1;
    request.id = requestIdFromRequest(req);
    request.command = "auth.me";
    request.args_json = "{}";
    const commands::CommandResponse response =
        registry_.execute(decision.caller, request);
    if (!response.ok) {
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, 500, "internal_error", "internal error");
    }

    // Augment the object result with the derived CSRF token the SPA needs. The
    // result_json is a trusted `{...}` object from the auth.me handler, but it
    // is reconstructed brace-aware (never spliced by a raw `}` search) so a
    // nested object or a string value containing `}` cannot corrupt the body.
    const std::optional<std::string> injected =
        injectCsrfToken(response.result_json, decision.csrf_token);
    std::string body = injected.has_value()
        ? *injected
        : identity_json(decision.caller.principal,
                        decision.caller.control_set,
                        decision.csrf_token);

    http::BeastResponse res = url_shortener::makeResponse(
        req, config, is_tls, 200, body, "application/json");
    res.set("X-Content-Type-Options", "nosniff");
    return res;
}

}  // namespace admin
}  // namespace url_shortener
