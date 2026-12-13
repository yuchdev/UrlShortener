#include "url_shortener/admin/http/admin_auth_endpoints.hpp"

#include <cctype>

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openssl/crypto.h>

#include "url_shortener/admin/http/admin_csrf.hpp"
#include "url_shortener/admin/http/admin_http_util.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/commands/json_scan.hpp"
#include "url_shortener/core/http_status.hpp"
#include "url_shortener/core/utils.hpp"
#include "url_shortener/http/request_handlers.hpp"
#include "url_shortener/security/control_set.hpp"

using namespace url_shortener::admin;
using namespace url_shortener::http;
namespace beast_http = boost::beast::http;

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
std::string setCookieValue(const std::string& raw_token, const AdminConfig& admin, bool is_tls, bool clear)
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
std::string identityJson(const std::string& username, ControlSet role, const std::string& csrf_token)
{
    std::string out = "{\"username\":";
    out += url_shortener::jsonString(username);
    out += ",\"role\":";
    out += url_shortener::jsonString(adminRoleString(role));
    out += ",\"permissions\":[";
    bool first = true;
    for (const std::string& perm : permissionsForRole(role)) {
        if (!first) {
            out += ',';
        }
        first = false;
        out += url_shortener::jsonString(perm);
    }
    out += "],\"csrf_token\":";
    out += url_shortener::jsonString(csrf_token);
    out += '}';
    return out;
}

std::string peerLabel(const std::optional<boost::asio::ip::address>& peer)
{
    return peer.has_value() ? peer->to_string() : std::string("unknown");
}

/**
 * @brief Zeroes a decoded login password in place when it goes out of scope.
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
        : _secret(secret)
    {
    }

    ~LoginSecretScrubber()
    {
        if (_secret.has_value() && !_secret->empty()) {
            OPENSSL_cleanse(_secret->data(), _secret->size());
        }
    }

    LoginSecretScrubber(const LoginSecretScrubber&) = delete;
    LoginSecretScrubber& operator=(const LoginSecretScrubber&) = delete;
    LoginSecretScrubber(LoginSecretScrubber&&) = delete;
    LoginSecretScrubber& operator=(LoginSecretScrubber&&) = delete;

private:
    ///< The decoded password holder; borrowed, not owned.
    std::optional<std::string>& _secret;
};

}  // namespace

std::optional<std::string> url_shortener::admin::injectCsrfToken(const std::string& result_json,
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
        out += ':';
        out += member.raw;  // exact source text of the value (never reparsed)
        out += ',';
    }
    out += "\"csrf_token\":";
    out += jsonString(csrf_token);
    out += '}';
    return out;
}

std::optional<std::string> url_shortener::admin::decodeLoginStringField(std::string_view body,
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
    const commands::json_member* member = commands::find_member(scanned.members, key);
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

AdminAuthEndpoints::AdminAuthEndpoints(std::shared_ptr<AdminAuthService> auth,
                                       std::shared_ptr<url_shortener::commands::CommandRegistry> registry,
                                       const AdminConfig& admin)
    : _auth(std::move(auth))
    , _registry(std::move(registry))
    , _admin(admin)
{
    if (!_auth) {
        throw std::invalid_argument("AdminAuthEndpoints: auth service is null");
    }
    if (!_registry) {
        throw std::invalid_argument("AdminAuthEndpoints: command registry is null");
    }
}

BeastResponse AdminAuthEndpoints::login(const BeastRequest& req,
                                        const ServerConfig& config,
                                        bool is_tls,
                                        const std::optional<boost::asio::ip::address>& peer) const
{
    // Host allowlist even on the session-exempt login path (R3).
    const auto host_header = req.find(beast_http::field::host);
    std::string host = host_header == req.end() ? std::string {} : std::string(host_header->value());
    for (char& character : host) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    if (!isAllowedAdminAuthority(_admin, host)) {
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   url_shortener::toUnsigned(beast_http::status::unauthorized),
                                                   "not_authenticated",
                                                   "not authenticated");
    }

    // Content-Type: application/json on login too (defence in depth,
    // T-133b/R5): blocks a cross-site HTML form login-CSRF. Checked before
    // parsing.
    const auto content_type_header = req.find(beast_http::field::content_type);
    const std::string_view content_type =
        content_type_header == req.end() ? std::string_view {} : std::string_view(content_type_header->value());
    if (!detail::isApplicationJson(content_type)) {
        return url_shortener::makeApiErrorResponse(
            req,
            config,
            is_tls,
            url_shortener::toUnsigned(beast_http::status::unsupported_media_type),
            "unsupported_media_type",
            "Content-Type must be application/json");
    }

    // Parse the body with the command-layer JSON tokenizer so escapes are
    // decoded identically to the way user.create stores the password; the
    // scan byte cap mirrors the request-hardening body limit.
    const std::string& body = req.body();
    commands::scan_limits limits;
    limits.max_bytes = config.max_request_body_bytes;
    const std::optional<std::string> username = decodeLoginStringField(body, "username", limits);
    std::optional<std::string> password = decodeLoginStringField(body, "password", limits);
    // Wipe the decoded password plaintext on every return path below (T-188).
    const LoginSecretScrubber scrub(password);
    // Reject an over-long (decoded) username BEFORE any credential work, with
    // the same generic failure (bounds the attacker-controlled audit
    // `console_user` and avoids wasted PBKDF2; T-144/CWE-770). 256 is
    // comfortably above any real username and above the audit field cap.
    static constexpr std::size_t k_max_username_len = 256;
    if (username && username->size() > k_max_username_len) {
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   url_shortener::toUnsigned(beast_http::status::unauthorized),
                                                   "not_authenticated",
                                                   "not authenticated");
    }
    if (!username || !password) {
        // Missing fields are an indistinguishable auth failure (no field
        // detail, R8/credential enumeration).
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   url_shortener::toUnsigned(beast_http::status::unauthorized),
                                                   "not_authenticated",
                                                   "not authenticated");
    }

    const LoginOutcome outcome = _auth->login(peerLabel(peer), *username, *password);
    if (outcome.rate_limited) {
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   url_shortener::toUnsigned(beast_http::status::too_many_requests),
                                                   "rate_limited",
                                                   "too many requests");
    }
    if (outcome.busy) {
        // The login throttle could not record this attempt (backend/lock
        // contention): refuse fail-closed with a fixed `503 busy`, identical
        // whether or not the password was correct — the credential check never
        // ran (close-review R2-L3). Same envelope as the admin dispatch
        // exception boundary; no `Set-Cookie`.
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   url_shortener::toUnsigned(beast_http::status::service_unavailable),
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
                                                   url_shortener::toUnsigned(beast_http::status::unauthorized),
                                                   "not_authenticated",
                                                   "invalid credentials");
    }

    // Success: the raw token goes ONLY into the Set-Cookie header, never the
    // body (ADR 0004 §2). The body carries the identity + derived CSRF token.
    const std::string csrf = deriveCsrfToken(_admin.csrf_key, outcome.session_id);
    http::BeastResponse res = url_shortener::makeResponse(req,
                                                          config,
                                                          is_tls,
                                                          url_shortener::toUnsigned(beast_http::status::ok),
                                                          identityJson(outcome.username, outcome.role, csrf),
                                                          "application/json");
    res.set(beast_http::field::set_cookie, setCookieValue(outcome.raw_token, _admin, is_tls, /*clear=*/false));
    res.set("X-Content-Type-Options", "nosniff");
    return res;
}

BeastResponse AdminAuthEndpoints::logout(const http::BeastRequest& req,
                                         const ServerConfig& config,
                                         bool is_tls,
                                         const AdminAuthDecision& decision,
                                         const std::optional<boost::asio::ip::address>& peer) const
{
    // The middleware already validated the session + CSRF (logout is a mutating
    // method) and handed us the raw token and the session caller. The service
    // records the `logout` audit event with a hashed peer (ADR 0004 §8).
    _auth->logout(decision.raw_token, peerLabel(peer), decision.caller.principal);
    http::BeastResponse res = url_shortener::makeResponse(
        req, config, is_tls, url_shortener::toUnsigned(beast_http::status::no_content), "", "");
    res.set(beast_http::field::set_cookie, setCookieValue("", _admin, is_tls, /*clear=*/true));
    res.set("X-Content-Type-Options", "nosniff");
    return res;
}

BeastResponse AdminAuthEndpoints::me(const BeastRequest& req,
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
    const commands::CommandResponse response = _registry->execute(decision.caller, request);
    if (!response.ok) {
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   url_shortener::toUnsigned(beast_http::status::internal_server_error),
                                                   "internal_error",
                                                   "internal error");
    }

    // Augment the object result with the derived CSRF token the SPA needs. The
    // `result_json` is a trusted `{...}` object from the auth.me handler, but it
    // is reconstructed brace-aware (never spliced by a raw `}` search) so a
    // nested object or a string value containing `}` cannot corrupt the body.
    const std::optional<std::string> injected = injectCsrfToken(response.result_json, decision.csrf_token);
    const std::string body = injected.has_value()
        ? *injected
        : identityJson(decision.caller.principal, decision.caller.control_set, decision.csrf_token);

    http::BeastResponse res = url_shortener::makeResponse(
        req, config, is_tls, url_shortener::toUnsigned(beast_http::status::ok), body, "application/json");
    res.set("X-Content-Type-Options", "nosniff");
    return res;
}
