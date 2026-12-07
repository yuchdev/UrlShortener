# 03 - Backend Tracking Endpoints and Ingest Front End

> Amended 2026-12-02 per ADR 0004 (superseded design replaced); amended
> 2026-12-04: the off-`io_context` write pipeline, `main.cpp` wiring, and the
> availability conjunct are split into subtask 06. This subtask owns the public
> HTTP handlers and the synchronous, database-free front end that validates and
> enqueues.

**Parent task:** 06.0 Fingerprint Provider and Suspicion Analyzer
**State:** ✅ Complete
**Depends on:** 01, 02
**Blocks:** 06

## Objective

Implement the public, unauthenticated tracking ingest as **dedicated
RouteRegistry handlers on the public listener** — **not** registry commands and
**not** admin endpoints — following the "outside the registry" precedent of
redirects/observability (ADR 0004 §6, §10). The handlers validate, rate-limit,
and hand off a **self-contained** `TrackingIngestItem` to the write pipeline
(subtask 06) **without touching any database on the request thread**. They are
strictly best-effort; the redirect fast path is untouched (no `enhanced_analytics`
interstitial, no `fingerprinting.mode`), and `commands__80_redirect_isolation_test`
must stay green.

## Files to add

Public handlers + front-end service (ADR 0004 §13):

```text
include/url_shortener/tracking/tracking_item.hpp          # TrackingIngestItem (self-contained value)
include/url_shortener/tracking/tracking_handlers.hpp
include/url_shortener/tracking/tracking_ingest_service.hpp
src/tracking/tracking_handlers.cpp
src/tracking/tracking_ingest_service.cpp
```

Both `.cpp` are added to a new `TRACKING_SOURCES` list in `sources.cmake`
(compiled into `url_shortener_common`). The queue, worker, and repository writes
live in subtask 06.

## Files to modify

```text
src/http/router_builder.cpp                                # register the tracking routes in the PUBLIC RouteRegistry
include/url_shortener/http/route_registry.hpp (+ .cpp)     # add the tracking route metadata (drives docs/api/README.md)
include/url_shortener/core/config.hpp                      # (if not already by subtask 01) ServerConfig::fingerprint consumed here
```

## API contract (public listener, `0.0.0.0`)

```http
POST /api/v1/tracking/fingerprint
POST /api/v1/tracking/redirect-beacon
```

Registered **after** redirects/observability, as their own resource family
(ADR 0004 §10). They are unauthenticated (the tracker runs in end-user browsers)
and expose no admin data.

## Types (described, not implemented)

- `tracking::TrackingIngestItem` (`tracking_item.hpp`): the value **moved** from
  the handler into the queue. Like `analytics::ClickEvent`, it is fully
  self-contained — owned `std::string`s, never a view into the Beast request
  buffer — carrying the request kind (`fingerprint` | `beacon`), `slug`, the raw
  provider payload text (already size-bounded to `max-body-bytes`, see validation
  below), the coarse-input fields the worker needs (the peer IP **string** to be
  coarsened + hashed on the worker thread, never stored raw), `referrer`,
  `user_agent`, and `collected_at`. **G1 / T-206:** the item carries **raw
  provider identifier values** (inside the still-raw payload text the normalizer
  parses on the worker), never any `*_hash`; it holds **no** hash and performs
  **no** hashing (hashing is the worker's job, subtask 06). The handler does not
  extract or forward any inbound field whose name ends in `_hash`.
- `tracking::TrackingIngestService` (`tracking_ingest_service.hpp`): the thin
  front end the handler calls. Method `bool enqueue(TrackingIngestItem item)`
  (move-in) `-> true` when buffered, `false` on drop/overflow/disabled. It owns a
  reference to the `tracking::BoundedTrackingQueue` (subtask 06) and nothing else;
  it opens no connection and reads no repository. (The normalize → score → persist
  orchestration runs on the worker thread in subtask 06, behind this queue.)
- `tracking::TrackingHandlers` (`tracking_handlers.hpp`): the two `HandlerFn`s
  registered in the public `RouteRegistry`; signature matches the existing public
  `HandlerFn` (`BeastRequest, const ServerConfig&, bool is_tls, const RouteContext&)
  -> BeastResponse`). They include **no** command-layer header
  (`commands__80`-style include isolation applies — see subtask 05).

## Requirements

1. **Gating.** Both handlers are live only when `ServerConfig::fingerprint`
   tracking is enabled **and** the write pipeline was constructed (subtask 06;
   which itself requires `--admin-enabled` + a usable identity salt). When tracking
   is off, the routes are **not registered at all**, so a tracking POST answers
   **exactly like any unmatched route** — the same status, headers, and body the
   public router returns for an unknown path — not a tracking-specific error and
   not a `503`. The only inherent on/off signal is 404-when-off vs. 202/204-when-on,
   which reveals nothing about any slug or link. There is no `mode` switch.
2. **Validation (synchronous, no DB).** Enforce `Content-Type: application/json`;
   set an explicit Beast parser `body_limit` on the tracking route equal to
   `--fingerprint-tracking-max-body-bytes` (default **16384**, `<= max_request_body_bytes`
   = 65536) so an oversize body is refused **while streaming**, not after Beast
   buffers its 1 MB default (G6 / T-209); require a syntactically valid `slug`
   (`isValidSlug`) and a `provider` drawn from the allowlisted set
   (`noop`/`thumbmark`/`fingerprint_pro`); reject stale/implausible `collected_at`
   timestamps; parse only with `core/utils.hpp` / `commands/json_scan.hpp` (no JSON
   library); never reflect raw input in an error body. Validation failures return a
   small fixed error (no raw echo); they do **not** enqueue.
3. **Rate limiting (D4 / T-210, direct-to-app).** Per-peer throttle via
   `IRateLimiter`, reusing the `apply_create_throttle` pattern, keyed
   `tracking:<peer>` where `<peer>` is the **resolved TCP peer address only, never
   a request header** (the as-built `command_bridge.cpp` rule); default limit
   **60** POSTs per **60 s** window (`--fingerprint-tracking-rate-limit` /
   `--fingerprint-tracking-window-seconds`). Over-limit → `429` without enqueuing.
   **Deployment expectation for this milestone:** the tracking endpoint is
   documented **direct-to-app** (TCP peer == end-user client); no
   `X-Forwarded-For` or other forwarded header is parsed or trusted for the
   throttle key or for peer identity. A trusted-proxy allowlist + bounded
   `X-Forwarded-For` parse is explicitly **deferred to a future deployment task**:
   behind a reverse proxy the throttle collapses to one bucket and the coarse IP
   dimension of the graph degrades — an accepted, recorded limitation for a
   direct-to-app deployment, not a silently-trusted header.
4. **Hand-off only.** On a valid POST the handler builds a `TrackingIngestItem`
   and calls `TrackingIngestService::enqueue` (move). It does **not** normalize,
   score, hash, resolve a link, or write — all of that is the worker's job
   (subtask 06). A full queue drops the item silently; the handler still returns a
   fast, non-committal `202`/`204` (success is "accepted for best-effort
   processing", never "persisted").
5. **Beacon.** `redirect-beacon` accepts a late `navigator.sendBeacon()` /
   `fetch(keepalive)` POST arriving after the redirect completed; its
   absence/failure is never an error anywhere else in the system. It is validated
   and enqueued by the same front end with request kind `beacon`.
6. **Best-effort isolation.** These handlers must never block, slow, or change the
   redirect response, and must do no blocking I/O on the `io_context` thread (no
   DB, no hashing, no link lookup — all deferred to the worker). The redirect fast
   path (`GET /{slug}`, `/r/{slug}`) is not modified and includes no
   tracking/command-layer headers.
7. **Indistinguishable responses (no oracle).** For a grammar-valid, well-formed
   POST while tracking is enabled, the response is **byte-identical and
   constant-timing** regardless of whether the slug names an existing, missing, or
   disabled link, and regardless of whether the event was accepted into the queue
   or dropped-on-overflow — the handler returns the same non-committal `202`/`204`
   in every case (success means "accepted for best-effort processing", never
   "persisted"). Slug **existence/state** is resolved only on the worker, after
   the handler has already returned, so the public response is never an oracle for
   link state. Only slug **grammar** (`400`) vs. grammar-valid (`202`/`204`)
   differs, which reveals nothing about any link.
8. **GPC / DNT backstop (D2 / T-214, binding).** A tracking POST carrying
   `Sec-GPC: 1` **or** `DNT: 1` is **accepted with the normal `202`/`204`
   response** (indistinguishable from any other accepted POST — no oracle) and then
   **dropped before enqueue**: nothing is queued, normalized, hashed, resolved, or
   persisted. This server-side backstop catches non-browser / non-compliant clients
   that ignore the tracker's own GPC/DNT gate (subtask 04). The check reads only
   those two request headers; it never reflects them in the response.

## Constraints

- The request path opens or touches **no** database — in particular never
  `admin_auth.db` (ADR 0004 §10, amended 2026-12-04). The only shared state the
  handler references is the ingest service's bounded queue and `ServerConfig`.
- Never persist or log a raw IP, raw fingerprint component, or the Fingerprint Pro
  API key (ADR 0004 §10, §11; CLAUDE.md secrets rule). The item carries the peer
  IP as a string only so the **worker** can coarsen+hash it; it is never stored
  raw and never logged.
- The tracking tables are **not** on the `db.*` allowlist (ADR 0004 §12).
- Handlers hold no admin-command or session logic; they are public ingest only.
- No raw IP, UA, provider payload, visitor id, salt, or API key is ever logged,
  put in a metric label, or reflected in an error body — on any path (accept,
  drop, validation-fail). Ingest metrics are count-only with fixed labels
  (accepted / dropped-overflow / rejected), never a peer or any PII.

## Security requirements

Standing requirements from the Task 06.0 threat model that bind this subtask:

- **[1 / T-206]** The item carries raw provider values only; the handler forwards
  no inbound `*_hash` field.
- **[8 / T-209 / G6]** Explicit Beast parser `body_limit` on the tracking route
  (`<= max_request_body_bytes`) so oversize is refused while streaming; queue
  admission is bounded (capacity pinned in subtask 06).
- **[9 / T-210 / D4]** Throttle keyed on the TCP peer only, never a header;
  endpoint documented direct-to-app for this milestone.
- **[11 / T-217]** Disabled tracking answers exactly like an unmatched route.
- **[2 / T-211]** No raw IP / UA / payload / visitor id / salt / API key in any
  log, metric label, or error body.
- **[12 / T-218]** No tracking/command/admin header in the redirect handlers; the
  redirect response is byte-identical with tracking on or off.

## Success criteria

- [ ] Valid `fingerprint`/`beacon` payloads validate and enqueue a self-contained
      `TrackingIngestItem` (no DB access on the request thread).
- [ ] Oversized, stale, or malformed payloads are rejected without reflecting raw
      input and without enqueuing.
- [ ] Both endpoints are per-peer rate-limited; over-limit returns `429` without
      enqueuing.
- [ ] Disabled tracking answers like an unmatched route (no error, no `mode`).
- [ ] `redirect-beacon` accepts late data without erroring.
- [ ] `commands__80_redirect_isolation_test` and the public-listener isolation
      test (subtask 05) stay green; the redirect path is unchanged; the handler
      sources include no command-layer or admin header.
