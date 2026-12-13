#include <chrono>
#include <optional>
#include <string>
#include <utility>

#include <url_shortener/analytics/click_event_queue.hpp>
#include <url_shortener/app/app_error.hpp>
#include <url_shortener/app/link_backend.hpp>
#include <url_shortener/core/utils.hpp>
#include <url_shortener/http/handlers/redirect_handlers.hpp>
#include <url_shortener/http/request_handlers.hpp>

#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

namespace url_shortener
{

namespace storage::memory
{
class InMemoryClickEventRepository;
}

storage::memory::InMemoryClickEventRepository& analyticsClickRepository();

namespace http
{
namespace
{

namespace bhttp = boost::beast::http;

std::string pathValue(const RouteContext& context, const std::string& name)
{
    const auto value = pathParam(context, name);
    return value.has_value() ? *value : std::string {};
}

void emitClickEvent(const BeastRequest& req,
                    const ::ServerConfig& config,
                    const std::string& slug,
                    const std::optional<Link>& link,
                    const uint16_t status_code)
{
    if (!config.analytics_enabled) {
        return;
    }

    ClickEvent event;
    event.event_id = url_shortener::generateId();
    event.occurred_at = url_shortener::currentTimestamp();
    event.slug = slug;
    if (link.has_value()) {
        event.link_id = link->id;
    }

    std::string host = req.base().count(bhttp::field::host)
        ? std::string(req.base().at(bhttp::field::host))
        : "";
    if (const auto pos = host.find(':'); pos != std::string::npos) {
        host = host.substr(0, pos);
    }
    event.domain = url_shortener::clampString(host, 255);
    event.status_code = status_code;
    event.referrer =
        url_shortener::headerString(req, bhttp::field::referer, 512);
    event.user_agent =
        url_shortener::headerString(req, bhttp::field::user_agent, 512);

    const std::string forwarded_for = req.base().count("X-Forwarded-For")
        ? std::string(req.base().at("X-Forwarded-For"))
        : "";
    const std::string client_source = forwarded_for.empty()
        ? "unknown"
        : url_shortener::clampString(forwarded_for, 128);
    event.client_id_hash = url_shortener::hashClientIdentifier(
        client_source, config.analytics_client_hash_salt);

    analytics::ClickEvent analytics_event;
    analytics_event.event_id = event.event_id;
    analytics_event.occurred_at = std::chrono::system_clock::now();
    analytics_event.slug = slug;
    analytics_event.link_id = link.has_value() ? link->id : std::string {};
    analytics_event.domain = event.domain;
    analytics_event.status_code = status_code;
    analytics_event.referrer = event.referrer.value_or(std::string {});
    analytics_event.user_agent = event.user_agent.value_or(std::string {});
    analytics_event.client_id_hash = event.client_id_hash;
    analyticsClickRepository().InsertBatch({std::move(analytics_event)},
                                           nullptr);

    (void)analyticsQueue(config).tryEnqueue(std::move(event));
}

BeastResponse redirectResponse(const BeastRequest& req,
                               const Link& link,
                               const bhttp::status redirect_status)
{
    BeastResponse res {redirect_status, req.version()};
    res.set(bhttp::field::server, "simple-http");
    res.set(bhttp::field::location, link.target_url);
    res.set("X-Request-Id", url_shortener::requestIdFromRequest(req));
    res.keep_alive(false);
    res.prepare_payload();
    return res;
}

void incrementRedirectStats(const Link& link)
{
    // The increment itself now lives in ILinkStore::recordRedirect
    // (02.0/05): the LegacyLinkStore default reproduces exactly what this
    // function did before (copy, bump the three counters, stamp
    // last_accessed_at, write back + invalidate cache), while a
    // repository-backed store records only a provisional delta with no I/O
    // on the request thread. Best effort: a false return never changes the
    // redirect response (C10).
    app::AppError ignored;
    (void)app::LinkBackend::store().recordRedirect(link, &ignored);
}

/**
 * @brief Builds the response for an active link whose stored
 * `target_url` is unusable as a `Location` header value.
 *
 * Defense-in-depth for data persisted before the validator rejected
 * control bytes (CWE-113 / CWE-93): the link resolved to an active
 * state, so a 404 would misreport it as missing — instead a 500 is
 * returned, reflecting that the server holds structurally unusable
 * stored data for a real slug. A 500 click event is emitted to keep
 * analytics consistent with the other redirect error paths. The
 * offending URL value is never logged.
 * @param req Current request, for version/request-id propagation.
 * @param config Server configuration for the error envelope.
 * @param is_tls `true` on HTTPS connections.
 * @param slug Resolved slug, for the emitted click event.
 * @param link Resolved active link carrying the unusable target.
 * @return A 500 `internal_error` API error response.
 */
BeastResponse unusableTargetError(const BeastRequest& req,
                                  const ::ServerConfig& config,
                                  const bool is_tls,
                                  const std::string& slug,
                                  const std::optional<Link>& link)
{
    emitClickEvent(req, config, slug, link, toUnsigned(bhttp::status::internal_server_error));
    return url_shortener::makeApiErrorResponse(req,
                                               config,
                                               is_tls,
                                               toUnsigned(bhttp::status::internal_server_error),
                                               "internal_error",
                                               "Link temporarily unavailable");
}

BeastResponse linkStateError(const BeastRequest& req,
                             const ::ServerConfig& config,
                             const bool is_tls,
                             const std::string& slug,
                             const std::optional<Link>& link)
{
    if (link.has_value()) {
        const auto status = url_shortener::resolveLinkStatus(*link);
        if (status == LinkStatus::deleted) {
            emitClickEvent(req, config, slug, link, toUnsigned(bhttp::status::not_found));
            return url_shortener::makeApiErrorResponse(
                req, config, is_tls, toUnsigned(bhttp::status::not_found), "link_deleted", "Link not found");
        }
        if (status == LinkStatus::disabled) {
            emitClickEvent(req, config, slug, link, toUnsigned(bhttp::status::gone));
            return url_shortener::makeApiErrorResponse(
                req, config, is_tls, toUnsigned(bhttp::status::gone), "link_disabled", "Link is disabled");
        }
        if (status == LinkStatus::expired) {
            emitClickEvent(req, config, slug, link, toUnsigned(bhttp::status::gone));
            return url_shortener::makeApiErrorResponse(
                req, config, is_tls, toUnsigned(bhttp::status::gone), "link_expired", "Link has expired");
        }
    }

    emitClickEvent(req, config, slug, link, toUnsigned(bhttp::status::not_found));
    return url_shortener::makeApiErrorResponse(
        req, config, is_tls, toUnsigned(bhttp::status::not_found), "not_found", "Link not found");
}

}  // namespace

BeastResponse handlePrefixedRedirect(const BeastRequest& req,
                                     const ::ServerConfig& config,
                                     const bool is_tls,
                                     const RouteContext& context)
{
    const auto slug = pathValue(context, "slug");
    if (!url_shortener::isValidSlug(slug)) {
        emitClickEvent(req, config, slug, std::nullopt, toUnsigned(bhttp::status::not_found));
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, toUnsigned(bhttp::status::not_found), "not_found", "Short code not found");
    }

    const auto link = app::LinkBackend::store().findBySlug(slug);
    if (!link.has_value()
        || url_shortener::resolveLinkStatus(*link) != LinkStatus::active)
    {
        return linkStateError(req, config, is_tls, slug, link);
    }

    if (!url_shortener::passwordGuardCheck(*link, req)
        || !url_shortener::rateLimitGuardAllow(*link, req))
    {
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   toUnsigned(bhttp::status::too_many_requests),
                                                   "feature_not_enabled",
                                                   "Request blocked by policy hook");
    }

    // Defense in depth: never write a control-byte-bearing target into the
    // Location header, even if it was stored before the validator rejected
    // such bytes (CWE-113 response splitting). Single cheap byte scan; the
    // fast path is otherwise unchanged.
    if (url_shortener::containsUnsafeUrlControlBytes(link->target_url)) {
        return unusableTargetError(req, config, is_tls, slug, link);
    }

    incrementRedirectStats(*link);

    const auto redirect_status = url_shortener::redirectStatusFor(*link);
    emitClickEvent(req, config, slug, link, static_cast<uint16_t>(toUnsigned(redirect_status)));
    return redirectResponse(req, *link, redirect_status);
}

BeastResponse handleRootRedirect(const BeastRequest& req,
                                 const ::ServerConfig& config,
                                 const bool is_tls,
                                 const RouteContext& context)
{
    if (req.method() != bhttp::verb::get) {
        return url_shortener::handleApplicationRequest(req, config, is_tls);
    }

    const auto slug = pathValue(context, "slug");
    if (!context.query_string.empty()) {
        return url_shortener::handleApplicationRequest(req, config, is_tls);
    }
    if (!url_shortener::isValidSlug(slug)) {
        return url_shortener::handleApplicationRequest(req, config, is_tls);
    }

    // Valid slug-shaped root paths are redirect attempts. Missing or inactive
    // links return redirect API errors instead of reading URI-store fallback
    // data.
    const auto link = app::LinkBackend::store().findBySlug(slug);
    if (!link.has_value()
        || url_shortener::resolveLinkStatus(*link) != LinkStatus::active)
    {
        return linkStateError(req, config, is_tls, slug, link);
    }

    if (!url_shortener::passwordGuardCheck(*link, req)
        || !url_shortener::rateLimitGuardAllow(*link, req))
    {
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   toUnsigned(bhttp::status::too_many_requests),
                                                   "feature_not_enabled",
                                                   "Request blocked by policy hook");
    }

    // Defense in depth: never write a control-byte-bearing target into the
    // Location header, even if it was stored before the validator rejected
    // such bytes (CWE-113 response splitting). Single cheap byte scan; the
    // fast path is otherwise unchanged.
    if (url_shortener::containsUnsafeUrlControlBytes(link->target_url)) {
        return unusableTargetError(req, config, is_tls, slug, link);
    }

    incrementRedirectStats(*link);

    const auto redirect_status = url_shortener::redirectStatusFor(*link);
    emitClickEvent(req, config, slug, link, static_cast<uint16_t>(toUnsigned(redirect_status)));
    return redirectResponse(req, *link, redirect_status);
}

}  // namespace http
}  // namespace url_shortener
