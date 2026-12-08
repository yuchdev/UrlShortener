#pragma once

#include <url_shortener/http/handler_types.hpp>

namespace url_shortener
{
namespace tracking
{

class TrackingIngestService;

/**
 * @brief Builds the `POST /api/v1/tracking/fingerprint` public handler bound to
 * @p service (Task 06.0 subtask 03).
 *
 * The returned `http::HandlerFn` matches the public handler signature exactly
 * and captures @p service by reference (which must outlive every dispatch). It
 * validates (Content-Type, tracking body cap, slug grammar, provider allowlist,
 * timestamp plausibility) and per-peer throttles on the `io_context` thread
 * with
 * **no** database access, applies the GPC/DNT backstop, builds a self-contained
 * @ref TrackingIngestItem, and enqueues it — returning a fixed, non-committal
 * `204` in every accepted/dropped/consent-dropped case (no oracle; req 7). This
 * header pulls in **no** command-layer include (subtask 05 isolation).
 * @param service The ingest front end the handler enqueues into; must outlive
 * the returned handler.
 * @return A ready-to-register `http::HandlerFn`.
 */
http::HandlerFn make_fingerprint_handler(TrackingIngestService& service);

/**
 * @brief Builds the `POST /api/v1/tracking/redirect-beacon` public handler
 * bound to @p service (Task 06.0 subtask 03 req 5).
 *
 * Identical validation/throttle/enqueue path to @ref make_fingerprint_handler
 * but stamps the item kind as `beacon`; it accepts a late
 * `navigator.sendBeacon()` / `fetch(keepalive)` POST whose absence or failure
 * is never an error anywhere else in the system.
 * @param service The ingest front end; must outlive the returned handler.
 * @return A ready-to-register `http::HandlerFn`.
 */
http::HandlerFn make_beacon_handler(TrackingIngestService& service);

}  // namespace tracking
}  // namespace url_shortener
