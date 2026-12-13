#include <cctype>
#include <string>
#include <string_view>
#include <utility>

#include "url_shortener/admin/http/admin_router_builder.hpp"

#include "url_shortener/core/http_status.hpp"
#include "url_shortener/http/request_handlers.hpp"

namespace url_shortener
{
namespace admin
{

namespace bhttp = boost::beast::http;

void decorateAdminApiResponse(http::BeastResponse& res)
{
    res.set("X-Content-Type-Options", "nosniff");
    res.set("Referrer-Policy", "no-referrer");
    res.set("X-Frame-Options", "DENY");
    res.set(bhttp::field::cache_control, "no-store");
}

AdminRouter::AdminRouter(AdminSessionMiddleware middleware,
                         AdminAuthEndpoints endpoints,
                         AdminCommandEndpoints command_endpoints,
                         AdminStaticAssetsHandler static_assets,
                         const AdminConfig& admin)
    : middleware_(std::move(middleware))
    , endpoints_(std::move(endpoints))
    , command_endpoints_(std::move(command_endpoints))
    , static_assets_(std::move(static_assets))
    , admin_(admin)
{
}

http::BeastResponse AdminRouter::dispatch(
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const std::optional<boost::asio::ip::address>& peer) const
{
    std::string_view target(req.target().data(), req.target().size());
    const std::size_t q = target.find('?');
    std::string_view path =
        (q == std::string_view::npos) ? target : target.substr(0, q);

    // One choke point: every API/error/terminal response is decorated with the
    // base security headers before it leaves the listener (IMPL-2). Static
    // responses carry their own header set and are returned directly.
    const auto api = [&](http::BeastResponse res)
    {
        decorateAdminApiResponse(res);
        return res;
    };
    const auto not_found = [&]() {
        return api(url_shortener::makeApiErrorResponse(
            req, config, is_tls, toUnsigned(bhttp::status::not_found), "not_found", "Route not found"));
    };

    static constexpr std::string_view k_api = "/admin/api/v1/";
    if (path.substr(0, k_api.size()) == k_api) {
        // Session-exempt login first (ADR 0004 §4).
        if (req.method() == bhttp::verb::post
            && path == "/admin/api/v1/auth/login")
        {
            return api(endpoints_.login(req, config, is_tls, peer));
        }

        // Every other /admin/api/v1/* is session-gated BEFORE route resolution,
        // so an anonymous request to any such path (including the not-yet-built
        // command adapters) is `401 not_authenticated`, never a 404 oracle
        // (success criterion). The middleware also runs the Host/idle/CSRF
        // checks.
        const AdminAuthDecision decision =
            middleware_.authorize(req, peer, is_tls);
        if (!decision.authorized) {
            return api(url_shortener::makeApiErrorResponse(req,
                                                           config,
                                                           is_tls,
                                                           decision.status,
                                                           decision.error_code,
                                                           decision.message));
        }

        if (req.method() == bhttp::verb::post
            && path == "/admin/api/v1/auth/logout")
        {
            return api(endpoints_.logout(req, config, is_tls, decision, peer));
        }
        if (req.method() == bhttp::verb::get && path == "/admin/api/v1/auth/me")
        {
            return api(endpoints_.me(req, config, is_tls, decision));
        }
        // Generic route -> command adapters (ADR 0004 §7), run as the
        // session-derived caller. A match renders the command outcome; no match
        // falls through to the terminal 404 (never the URI store — this is a
        // separate acceptor/router, threat model T-141).
        if (std::optional<http::BeastResponse> handled =
                command_endpoints_.dispatch(req,
                                            config,
                                            is_tls,
                                            decision.caller,
                                            decision.session_id,
                                            peer))
        {
            return api(std::move(*handled));
        }
        return not_found();
    }

    // Static SPA under /admin (and the history fallback). No session required;
    // the login page must load unauthenticated. The Host allowlist still
    // applies (defense in depth, IMPL-5): a DNS-rebound origin cannot even load
    // the bundle.
    static constexpr std::string_view k_admin = "/admin";
    if (path == k_admin || path.substr(0, k_admin.size() + 1) == "/admin/") {
        const auto host_hdr = req[bhttp::field::host];
        std::string host(host_hdr.data(), host_hdr.size());
        for (char& c : host) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (!isAllowedAdminAuthority(admin_, host)) {
            return not_found();
        }
        return static_assets_.serve(req, config, is_tls);
    }

    return not_found();
}

AdminRouter AdminRouterBuilder::buildAdminRouter(
    std::shared_ptr<AdminAuthService> auth,
    std::shared_ptr<commands::CommandRegistry> registry,
    const AdminConfig& admin,
    std::shared_ptr<PersistentAuditSink> audit_sink,
    const std::string& ip_hash_salt,
    std::shared_ptr<const IClock> clock)
{
    // Each component validates its own non-null contract (throws
    // std::invalid_argument), so a null handle fails here, at composition.
    AdminSessionMiddleware middleware(auth, admin, clock);
    if (audit_sink) {
        middleware.setAuditTrail(audit_sink, ip_hash_salt);
    }
    return AdminRouter(
        std::move(middleware),
        AdminAuthEndpoints(auth, registry, admin),
        AdminCommandEndpoints(registry, admin, clock, audit_sink, ip_hash_salt),
        AdminStaticAssetsHandler(admin.assets_dir),
        admin);
}

}  // namespace admin
}  // namespace url_shortener
