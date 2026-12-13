#include "url_shortener/admin/http/admin_session_middleware.hpp"

#include <cctype>
#include <cstdint>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "url_shortener/admin/http/admin_csrf.hpp"
#include "url_shortener/admin/http/admin_http_util.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/analytics/client_id_hasher.hpp"
#include "url_shortener/core/http_status.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

namespace bhttp = boost::beast::http;

/**
 * @brief The strict `Host`/`Origin` authority allowlist for the admin listener.
 *
 * Always admits the loopback authorities (`127.0.0.1:port`, `[::1]:port`,
 * `localhost:port`); when the configured bind address is non-loopback it is
 * added too, so an explicit admin host still works. A `Host`/`Origin` outside
 * this set is a DNS-rebinding attempt and is refused before auth (T-132/R3).
 * @param admin The admin config (bind address + port).
 * @return The lowercase `host:port` authorities considered same-origin.
 */
std::string to_lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

/**
 * @brief Extracts the lowercase `host:port` authority from an origin/referer
 * URL.
 * @param url An `Origin` (`scheme://host:port`) or `Referer`
 * (`scheme://host:port/path`) value.
 * @return The lowercase authority (`host:port`), or an empty string when the
 * input has no `://` separator.
 */
std::string authority_of(std::string_view url)
{
    const std::size_t scheme = url.find("://");
    if (scheme == std::string_view::npos) {
        return {};
    }
    std::string_view rest = url.substr(scheme + 3);
    const std::size_t slash = rest.find('/');
    if (slash != std::string_view::npos) {
        rest = rest.substr(0, slash);
    }
    return to_lower(std::string(rest));
}

}  // namespace

IClock& defaultAdminClock()
{
    static SystemClock clock;
    return clock;
}

std::shared_ptr<const IClock> defaultAdminClockPtr()
{
    // Non-deleting handle over the program-lifetime static clock.
    static const std::shared_ptr<const IClock> handle(&defaultAdminClock(), [](const IClock*) {});
    return handle;
}

bool isMutatingMethod(bhttp::verb method)
{
    return method == bhttp::verb::post || method == bhttp::verb::patch || method == bhttp::verb::put
        || method == bhttp::verb::delete_;
}

bool isAllowedAdminAuthority(const AdminConfig& admin, const std::string& authority)
{
    if (authority.empty()) {
        return false;
    }
    const std::string port = std::to_string(admin.port);
    const std::vector<std::string> allowed = {
        "127.0.0.1:" + port, "[::1]:" + port, "localhost:" + port, admin.bind_address + ":" + port};
    return std::find(allowed.begin(), allowed.end(), authority) != allowed.end();
}

AdminSessionMiddleware::AdminSessionMiddleware(std::shared_ptr<AdminAuthService> auth,
                                               const AdminConfig& admin,
                                               std::shared_ptr<const IClock> clock)
    : auth_(std::move(auth))
    , admin_(admin)
    , clock_(std::move(clock))
{
    if (!auth_) {
        throw std::invalid_argument("AdminSessionMiddleware: auth service is null");
    }
    if (!clock_) {
        throw std::invalid_argument("AdminSessionMiddleware: clock is null");
    }
}

void AdminSessionMiddleware::setAuditTrail(std::shared_ptr<PersistentAuditSink> sink, std::string ip_hash_salt)
{
    audit_sink_ = std::move(sink);
    ip_hash_salt_ = std::move(ip_hash_salt);
}

std::string AdminSessionMiddleware::sessionCookie(const http::BeastRequest& req)
{
    const auto header = req[bhttp::field::cookie];
    std::string_view cookies(header.data(), header.size());
    static constexpr std::string_view k_name = "admin_session=";
    std::size_t pos = 0;
    while (pos < cookies.size()) {
        // Skip leading spaces / semicolons between cookie pairs.
        while (pos < cookies.size() && (cookies[pos] == ' ' || cookies[pos] == ';')) {
            ++pos;
        }
        std::size_t end = cookies.find(';', pos);
        if (end == std::string_view::npos) {
            end = cookies.size();
        }
        std::string_view pair = cookies.substr(pos, end - pos);
        if (pair.size() > k_name.size() && pair.substr(0, k_name.size()) == k_name) {
            return std::string(pair.substr(k_name.size()));
        }
        pos = end + 1;
    }
    return {};
}

AdminAuthDecision AdminSessionMiddleware::authorize(const http::BeastRequest& req,
                                                    const std::optional<boost::asio::ip::address>& peer,
                                                    bool is_tls) const
{
    (void)is_tls;

    AdminAuthDecision decision;

    // Peer is audit-only; never an authorization input (R15). On every deny
    // path emit a rate-bounded `permission_denied` row carrying the fixed deny
    // reason (no attacker free text) and a HASHED peer (never a raw IP), so the
    // trail records refused access without a flood vector (ADR §8, R16/C7).
    // @p console_user names the session's user ONLY when the session has
    // already been validated by the time of the deny (the mutating-method
    // defences: content-type, origin, CSRF). For the pre-session denials (host,
    // no cookie, inactive/expired session) there is no trustworthy user, so it
    // stays empty. This closes the gap where a CSRF-refused request from a
    // VALID session was audited with an empty `console_user`.
    const auto emit_denied = [&](const std::string& reason, const std::string& console_user) {
        if (audit_sink_ == nullptr) {
            return;
        }
        std::string peer_raw;
        std::string peer_hash;
        if (peer.has_value()) {
            peer_raw = peer->to_string();
            if (!ip_hash_salt_.empty()) {
                analytics::ClientIdHashConfig cfg;
                cfg.salt = ip_hash_salt_;
                peer_hash = analytics::ClientIdHasher::Hash(peer_raw, cfg, nullptr);
            }
        }
        storage::AdminAuditRecord row;
        row.occurred_at = detail::toEpoch(clock_->now());
        row.console_user = console_user;  // sanitised/bounded by the sink
        row.transport = "admin";
        row.action = "permission_denied";
        row.target_type = "session";
        row.result = reason;
        if (!peer_hash.empty()) {
            row.source_ip_hash = peer_hash;
        }
        row.metadata_json = PersistentAuditSink::buildMetadataJson({{"reason", reason}});
        // One shared dedup-key construction with AdminAuthService: prefer the
        // hashed peer, fall back to the raw peer when hashing is disabled
        // (R16). The validated session user (empty for a pre-session denial) is
        // the key subject, so one user's bounded deny row cannot suppress
        // another user's on the shared loopback peer; an anonymous (user-less)
        // deny stays peer-keyed and so remains bounded per peer per reason
        // (D2).
        audit_sink_->recordTransportEventBounded(
            row,
            boundedAuditDedupKey("denied", peer_hash, peer_raw, reason, console_user),
            static_cast<std::int64_t>(admin_.login_rate_window_seconds));
    };
    const auto deny = [&](unsigned status,
                          const char* code,
                          const char* msg,
                          const std::string& console_user = {}) -> AdminAuthDecision {
        decision.status = status;
        decision.error_code = code;
        decision.message = msg;
        emit_denied(code, console_user);
        return decision;
    };

    // 1. Host allowlist (DNS-rebinding defence, T-132/R3): before any auth. A
    //    rebound remote page presents an attacker Host, so refuse it as
    //    unauthenticated for this listener. Kept within the ADR §7 code
    //    vocabulary (not_authenticated).
    const auto host_hdr = req[bhttp::field::host];
    const std::string host = to_lower(std::string(host_hdr.data(), host_hdr.size()));
    if (!isAllowedAdminAuthority(admin_, host)) {
        return deny(toUnsigned(bhttp::status::unauthorized), "not_authenticated", "not authenticated");
    }

    // 2. Session: introspect the cookie (pre-bump, so idle is meaningful).
    const std::string raw_token = sessionCookie(req);
    if (raw_token.empty()) {
        return deny(toUnsigned(bhttp::status::unauthorized), "not_authenticated", "not authenticated");
    }
    const SessionView view = auth_->introspect(raw_token);
    if (!view.active) {
        return deny(toUnsigned(bhttp::status::unauthorized), "not_authenticated", "not authenticated");
    }

    const long long now = detail::toEpoch(clock_->now());

    // 3. Idle check (T-130/R1) against the PRE-BUMP activity timestamp. A
    //    never-used session measures idle from creation. Boundary: a session
    //    exactly at the limit (delta == window) is still valid; only a strict
    //    overshoot expires.
    const long long baseline = view.last_used_at_epoch >= 0 ? view.last_used_at_epoch : view.created_at_epoch;
    if (now - baseline > static_cast<long long>(admin_.session_idle_seconds)) {
        return deny(toUnsigned(bhttp::status::unauthorized), "not_authenticated", "not authenticated");
    }

    // 3b. Absolute-expiry check against session creation (defense in depth; the
    //     broker also enforces absolute expiry independently via the session's
    //     expires_at). Enforced here too so it is deterministically testable
    //     with the injected clock.
    if (now - view.created_at_epoch > static_cast<long long>(admin_.session_absolute_seconds)) {
        return deny(toUnsigned(bhttp::status::unauthorized), "not_authenticated", "not authenticated");
    }

    // 4. Mutating-method defences: content-type (T-133b/R5), origin/referer
    //    (R3), CSRF (T-133/R4).
    if (isMutatingMethod(req.method())) {
        const auto content_type = req[bhttp::field::content_type];
        if (!detail::isApplicationJson(std::string_view(content_type.data(), content_type.size()))) {
            return deny(toUnsigned(bhttp::status::unsupported_media_type),
                        "unsupported_media_type",
                        "Content-Type must be application/json",
                        view.username);
        }

        // Origin (or, absent it, Referer): if present it must be an allowed
        // admin authority; a rebound page's origin is refused (T-132/R3).
        const auto origin_hdr = req[bhttp::field::origin];
        std::string present_authority;
        if (!origin_hdr.empty()) {
            present_authority = authority_of(std::string_view(origin_hdr.data(), origin_hdr.size()));
        }
        else {
            const auto referer_hdr = req[bhttp::field::referer];
            if (!referer_hdr.empty()) {
                present_authority = authority_of(std::string_view(referer_hdr.data(), referer_hdr.size()));
            }
        }
        if (!present_authority.empty() && !isAllowedAdminAuthority(admin_, present_authority)) {
            return deny(
                toUnsigned(bhttp::status::unauthorized), "not_authenticated", "not authenticated", view.username);
        }

        const auto csrf_hdr = req["X-CSRF-Token"];
        const std::string presented(csrf_hdr.data(), csrf_hdr.size());
        if (!verifyCsrfToken(admin_.csrf_key, view.session_id, presented)) {
            return deny(toUnsigned(bhttp::status::forbidden), "csrf_failed", "csrf validation failed", view.username);
        }
    }

    // 5. Authorized. control_set comes ONLY from the session (R15). Bump
    //    activity so the idle window resets.
    auth_->touch(raw_token);
    decision.authorized = true;
    decision.caller.principal = view.username;
    decision.caller.control_set = view.role;
    decision.caller.transport = "admin";
    decision.csrf_token = deriveCsrfToken(admin_.csrf_key, view.session_id);
    decision.raw_token = raw_token;
    decision.session_id = view.session_id;
    return decision;
}

}  // namespace admin
}  // namespace url_shortener
