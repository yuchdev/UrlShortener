#include <ctime>
#include <optional>
#include <string>

#include "url_shortener/tracking/tracking_handlers.hpp"

#include <boost/beast/http.hpp>
#include <url_shortener/core/config.hpp>
#include <url_shortener/core/http_status.hpp>
#include <url_shortener/core/utils.hpp>
#include <url_shortener/http/request_handlers.hpp>
#include <url_shortener/http/tracking_throttle.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>
#include <url_shortener/tracking/tracking_item.hpp>

namespace url_shortener
{
namespace tracking
{

namespace
{

namespace bhttp = boost::beast::http;

using http::BeastRequest;
using http::BeastResponse;
using http::RouteContext;

///< Plausibility window for a client `collected_at` relative to the handler's
///< wall clock: a timestamp older than this (31 days) is treated as stale.
constexpr long long k_max_collected_age_seconds = 31LL * 24LL * 60LL * 60LL;

///< A `collected_at` more than this far in the future (1 day) is implausible.
constexpr long long k_max_collected_skew_seconds = 24LL * 60LL * 60LL;

/**
 * @brief The fixed, non-committal accepted response (`204 No Content`, no
 * body).
 *
 * Byte-identical for an accepted, dropped-on-overflow, or GPC/DNT-dropped POST
 * (no oracle; subtask 03 req 7). Carries no request input.
 * @param req The incoming request (version/keep-alive mirroring only).
 * @param config Server configuration (standard headers).
 * @param is_tls `true` on the HTTPS listener.
 * @return The 204 response.
 */
BeastResponse accepted_response(const BeastRequest& req,
                                const ::ServerConfig& config,
                                bool is_tls)
{
    return url_shortener::makeResponse(req, config, is_tls, toUnsigned(bhttp::status::no_content), "", "");
}

/**
 * @brief A generic validation-failure response that reflects **no** request
 * input (subtask 03 req 2; T-211).
 * @param req The incoming request.
 * @param config Server configuration.
 * @param is_tls `true` on the HTTPS listener.
 * @param status The HTTP status (400/413/415).
 * @param code The fixed machine code.
 * @return The error response.
 */
BeastResponse reject_response(const BeastRequest& req,
                              const ::ServerConfig& config,
                              bool is_tls,
                              unsigned status,
                              const std::string& code)
{
    return url_shortener::makeApiErrorResponse(
        req, config, is_tls, status, code, "invalid tracking request");
}

/**
 * @brief Whether @p value is one of the fixed provider labels.
 * @param value The candidate provider string.
 * @return `true` for `noop`/`thumbmark`/`fingerprint_pro`.
 */
bool is_allowed_provider(const std::string& value)
{
    return value == "noop" || value == "thumbmark"
        || value == "fingerprint_pro";
}

/**
 * @brief Reads a request header case-insensitively as a `std::string`.
 * @param req The request.
 * @param name The header name.
 * @return The header value, or an empty string when absent.
 */
std::string header_value(const BeastRequest& req, const char* name)
{
    const auto it = req.find(name);
    if (it == req.end()) {
        return std::string();
    }
    return std::string(it->value());
}

/**
 * @brief Whether the client signalled Global Privacy Control or Do-Not-Track
 * (D2 / T-214): a `Sec-GPC: 1` or `DNT: 1` header.
 * @param req The request.
 * @return `true` when either header equals `1`.
 */
bool consent_opt_out(const BeastRequest& req)
{
    return header_value(req, "Sec-GPC") == "1"
        || header_value(req, "DNT") == "1";
}

/**
 * @brief The shared validate -> consent-drop -> throttle -> enqueue path for
 * both tracking endpoints (consent is checked before the throttle so an
 * opted-out request never consumes throttle budget; code-review fix).
 * @param kind Which endpoint produced the request.
 * @param service The ingest front end.
 * @param req The incoming request.
 * @param config Server configuration.
 * @param is_tls `true` on the HTTPS listener.
 * @param context Routing context (peer only; slug comes from the body).
 * @return The response to return to the client.
 */
BeastResponse handle(TrackingItemKind kind,
                     TrackingIngestService& service,
                     const BeastRequest& req,
                     const ::ServerConfig& config,
                     bool is_tls,
                     const RouteContext& context)
{
    TrackingIngestMetrics& metrics = service.metrics();

    // 1. Content-Type: application/json (a cheap cross-origin abuse filter, not
    //    a security boundary; threat model "CORS is not a control here").
    const std::string content_type = header_value(req, "Content-Type");
    if (content_type.find("application/json") == std::string::npos) {
        metrics.rejected.fetch_add(1, std::memory_order_relaxed);
        return reject_response(
            req, config, is_tls, toUnsigned(bhttp::status::unsupported_media_type), "unsupported_media_type");
    }

    // 2. Tracking-route body cap (<= max_request_body_bytes; the session
    // already
    //    rejected anything above that). Oversize is refused without enqueuing
    //    and reflects no input (G6 / T-209).
    const std::string& body = req.body();
    if (body.size() > config.fingerprint.tracking_max_body_bytes) {
        metrics.rejected.fetch_add(1, std::memory_order_relaxed);
        return reject_response(req, config, is_tls, toUnsigned(bhttp::status::payload_too_large), "payload_too_large");
    }

    // 3. GPC/DNT consent backstop, BEFORE the throttle and the remaining
    //    validation (code-review fix): an opted-out request always answers the
    //    uniform 204, is never enqueued, and consumes no per-peer throttle
    //    budget — so an over-budget peer that signals `Sec-GPC: 1`/`DNT: 1`
    //    gets 204, never 429 (D2 / T-214). Content-Type and body-size are still
    //    enforced above so a malformed request is rejected regardless of
    //    consent.
    if (consent_opt_out(req)) {
        metrics.consent_dropped.fetch_add(1, std::memory_order_relaxed);
        return accepted_response(req, config, is_tls);
    }

    // 4. Slug grammar (never existence; that is resolved only on the worker).
    const std::optional<std::string> slug =
        extractJsonStringField(body, "slug");
    if (!slug.has_value() || !isValidSlug(*slug)) {
        metrics.rejected.fetch_add(1, std::memory_order_relaxed);
        return reject_response(req, config, is_tls, toUnsigned(bhttp::status::bad_request), "invalid_request");
    }

    // 5. Provider: allowlisted when present; absent falls back to the
    // configured
    //    provider; a present-but-unknown claim is rejected (T-212).
    std::string provider = config.fingerprint.provider;
    const std::optional<std::string> provider_field =
        extractJsonStringField(body, "provider");
    if (provider_field.has_value()) {
        if (!is_allowed_provider(*provider_field)) {
            metrics.rejected.fetch_add(1, std::memory_order_relaxed);
            return reject_response(req, config, is_tls, toUnsigned(bhttp::status::bad_request), "invalid_request");
        }
        provider = *provider_field;
    }

    // 6. Timestamp plausibility. `collected_at` is a JSON NUMBER of epoch
    //    seconds — the canonical wire form shared with FingerprintNormalizer
    //    and the fixtures. Absent is allowed. When PRESENT it must parse as a
    //    bare JSON integer: a string form ("1700000000"), a value carrying a
    //    fraction or exponent (1735000000.9, 1e3), or any other non-integer
    //    token is rejected (400) rather than silently skipping the freshness
    //    check — closing the gap where a stringified or fractional number
    //    bypassed the stale/future bound (Defect B + code-review nit). Stale (>
    //    31 days) / future (> 1 day) is likewise rejected. The reject reflects
    //    no input (T-211).
    long long collected_at = 0;
    if (hasJsonField(body, "collected_at")) {
        const std::optional<long long> collected_field =
            extractJsonIntegerField(body, "collected_at");
        if (!collected_field.has_value()) {
            metrics.rejected.fetch_add(1, std::memory_order_relaxed);
            return reject_response(req, config, is_tls, toUnsigned(bhttp::status::bad_request), "invalid_request");
        }
        collected_at = *collected_field;
        const long long now = static_cast<long long>(std::time(nullptr));
        if (collected_at < now - k_max_collected_age_seconds
            || collected_at > now + k_max_collected_skew_seconds)
        {
            metrics.rejected.fetch_add(1, std::memory_order_relaxed);
            return reject_response(req, config, is_tls, toUnsigned(bhttp::status::bad_request), "invalid_request");
        }
    }

    // 7. Per-peer throttle (TCP peer only, never a header; D4 / T-210). Runs
    //    AFTER the consent backstop so an opted-out request never consumes
    //    throttle budget and an over-budget opted-out peer still gets 204.
    if (std::optional<BeastResponse> throttled =
            http::apply_tracking_throttle(req, config, is_tls, context))
    {
        metrics.throttled.fetch_add(1, std::memory_order_relaxed);
        return std::move(*throttled);
    }

    // 8. Build the self-contained item and hand off (no DB, no hashing here).
    TrackingIngestItem item;
    item.kind = kind;
    item.slug = *slug;
    item.provider = provider;
    item.raw_payload = body;
    if (const std::optional<std::string> request_id =
            extractJsonStringField(body, "request_id"))
    {
        item.provider_request_id = *request_id;
    }
    if (context.peer.has_value()) {
        item.peer_ip = context.peer->to_string();
    }
    item.referrer = header_value(req, "Referer");
    item.user_agent = header_value(req, "User-Agent");
    item.collected_at = collected_at;

    // enqueue() bumps accepted/dropped_overflow; the response is identical
    // either way (success means "accepted for best-effort processing").
    service.enqueue(std::move(item));
    return accepted_response(req, config, is_tls);
}

}  // namespace

http::HandlerFn make_fingerprint_handler(TrackingIngestService& service)
{
    TrackingIngestService* svc = &service;
    return [svc](const BeastRequest& req,
                 const ::ServerConfig& config,
                 bool is_tls,
                 const RouteContext& context)
    {
        return handle(
            TrackingItemKind::fingerprint, *svc, req, config, is_tls, context);
    };
}

http::HandlerFn make_beacon_handler(TrackingIngestService& service)
{
    TrackingIngestService* svc = &service;
    return [svc](const BeastRequest& req,
                 const ::ServerConfig& config,
                 bool is_tls,
                 const RouteContext& context)
    {
        return handle(
            TrackingItemKind::beacon, *svc, req, config, is_tls, context);
    };
}

}  // namespace tracking
}  // namespace url_shortener
