#pragma once

#include <optional>

#include <url_shortener/http/handler_types.hpp>

namespace url_shortener
{
namespace http
{

/**
 * @brief Applies the per-peer tracking ingest throttle, reusing the
 * `apply_create_throttle` pattern keyed on the TCP peer only (D4 / T-210;
 * Task 06.0 subtask 03 req 3).
 *
 * Declared in this neutral HTTP header (no command-layer include) so the public
 * tracking handlers can throttle without reaching into the command bridge; the
 * implementation lives in `command_bridge.cpp` next to the shared limiter
 * accessor. The key is `tracking:<peer>` where `<peer>` is
 * `RouteContext::peer` (the resolved TCP peer address), **never** a request
 * header; a peerless request falls into a fixed shared bucket (`peer:unknown`)
 * rather than bypassing the throttle (fail-closed). The limit/window come from
 * `ServerConfig::fingerprint` (`tracking_rate_limit` / `tracking_rate_window_seconds`).
 * A limiter failure fails open (Redis-down convention) and never blocks a POST.
 *
 * @param req The incoming request (used only to mirror version/keep-alive in
 * the 429 envelope; no request field is reflected).
 * @param config Server configuration; supplies the tracking rate limit/window.
 * @param is_tls `true` on the HTTPS listener.
 * @param context Routing context; only `context.peer` is read for the key.
 * @return A generic `429 rate_limited` response (reflecting no input) when the
 * peer is over its limit; `std::nullopt` when the POST may proceed (within
 * limit, throttle disabled, no limiter wired, or a fail-open limiter error).
 */
std::optional<BeastResponse> apply_tracking_throttle(const BeastRequest& req,
                                                     const ::ServerConfig& config,
                                                     bool is_tls,
                                                     const RouteContext& context);

}  // namespace http
}  // namespace url_shortener
