#pragma once

#include <string>

namespace url_shortener
{
namespace tracking
{

/**
 * @brief Which public tracking endpoint produced an ingest item (ADR 0004 §10,
 * Task 06.0 subtask 03).
 *
 * The write pipeline (subtask 06) treats both kinds identically today; the kind
 * is carried for metrics and future per-kind handling (e.g. a late beacon vs. a
 * primary fingerprint collection).
 */
enum class TrackingItemKind
{
    ///< `POST /api/v1/tracking/fingerprint`: a primary fingerprint collection.
    fingerprint,

    ///< `POST /api/v1/tracking/redirect-beacon`: a late `navigator.sendBeacon`
    ///< / `fetch(keepalive)` POST arriving after a redirect completed.
    beacon
};

/**
 * @brief The self-contained value moved from a public tracking handler into the
 * ingest queue (ADR 0004 §10/§13; Task 06.0 subtask 03).
 *
 * Like `analytics::ClickEvent`, every field is an **owned** `std::string`,
 * never a view into the Beast request buffer, so the item outlives the request
 * and can cross the thread boundary into `TrackingIngestWorker` safely.
 *
 * **Raw values only, never a hash (G1 / T-206, binding).** The item carries the
 * provider's **raw** payload text (parsed later by `FingerprintNormalizer` on
 * the worker thread) and the raw peer IP string (coarsened + hashed only on the
 * worker). It holds **no** `*_hash` field and performs **no** hashing; the
 * handler never extracts or forwards any inbound field whose name ends in
 * `_hash`. The raw IP / user-agent / payload are transient inputs the worker
 * consumes and are never stored raw, logged, put in a metric label, or
 * reflected in a response (T-211).
 */
struct TrackingIngestItem
{
    ///< Which endpoint produced the item.
    TrackingItemKind kind = TrackingItemKind::fingerprint;

    ///< The grammar-validated slug the event is correlated to (existence/state
    ///< is resolved only on the worker, never on the request thread — no
    ///< oracle).
    std::string slug;

    ///< The allowlisted provider label (`noop`/`thumbmark`/`fingerprint_pro`),
    ///< already validated by the handler; the worker never trusts a free client
    ///< string for `fingerprint.provider` (T-212).
    std::string provider;

    ///< The raw provider payload text, already size-bounded to
    ///< `--fingerprint-tracking-max-body-bytes`. Parsed **only** by
    ///< `FingerprintNormalizer` on the worker (contract C1). Never stored raw,
    ///< never logged.
    std::string raw_payload;

    ///< The provider request/verification id (diagnostic; Fingerprint Pro).
    ///< Never a stored join key; never a secret itself.
    std::string provider_request_id;

    ///< The resolved TCP peer address as a string, carried so the **worker**
    ///< can coarsen (`IdentityHasher::coarsenIp`) + hash it. Never stored raw,
    ///< never logged (client PII, T-211). Empty when the peer could not be
    ///< resolved.
    std::string peer_ip;

    ///< The raw `Referer` header value; reduced to origin-only +
    ///< control-stripped
    ///< + length-capped on the worker before storage (T-212). Never stored raw.
    std::string referrer;

    ///< The raw `User-Agent` header value; transient, used only for the
    ///< client-hint rule on the worker and **never stored** (no UA column,
    ///< T-211).
    std::string user_agent;

    ///< Client-reported collection time, UTC epoch seconds (`0` when absent).
    ///< Advisory only: the worker stamps `occurred_at` from its injected clock.
    long long collected_at = 0;
};

}  // namespace tracking
}  // namespace url_shortener
