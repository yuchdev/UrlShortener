# 06 - Backend Tracking Write Pipeline, Wiring, and Availability

> New 2026-12-04. Split out of subtask 03 to own the load-bearing cross-task
> seam: how a public tracking POST becomes rows in task 05.0's identity store
> without touching the redirect fast path or the public request thread. Resolves
> the open point left by the 2026-12-04 status note and
> [ADR 0004 §10 (amended 2026-12-04)](/docs/adr/0004-admin-console-reconciliation.md).

**Parent task:** 06.0 Fingerprint Provider and Suspicion Analyzer
**State:** ✅ Complete
**Depends on:** 01, 02, 03, and task 05.0 (identity schema + repositories +
`analytics::IdentityHasher` + `storage::generateIdentityId`)
**Blocks:** 05

## Objective

Build the off-`io_context` write pipeline that drains the ingest queue (subtask
03) and persists normalized, risk-scored, hash-only rows into task 05.0's
identity/tracking tables; wire it in `src/main.cpp`; enforce the
tracking-requires-admin+salt startup gate; and add the `--fingerprint-tracking-enabled`
conjunct to `analytics.overview`'s `tracking.available`. The redirect fast path
is untouched and the public request thread never opens `admin_auth.db`.

## Resolved write-path design (authoritative summary)

1. **Where the rows live:** unchanged — the Task 05.0 tables in
   `<admin-data-dir>/admin_auth.db` (`0600`), bootstrapped by
   `SqlIdentitySchema::Bootstrap` when `--admin-enabled`. No new store, no move.
2. **Who writes, on which thread:** a new `tracking::TrackingIngestWorker` on its
   **own** `std::thread`, off the public `io_context`. It is **not** the existing
   `analytics::AnalyticsWorker` (that drains `click_events` via
   `IClickEventRepository`, a different store and the one analytics thread
   boundary). The design mirrors the analytics pipeline (`BoundedClickEventQueue`
   + `AnalyticsWorker`) but is an independent queue+worker so the click-event hot
   path and the `commands__80` isolation surface are untouched.
3. **Write connection:** the worker uses **writer-dedicated** SQL identity
   repository instances (one SOCI session each, `PRAGMA busy_timeout` set),
   distinct from the admin read-side repos on the admin thread. Single-writer +
   busy_timeout; **no WAL** (that would be a cross-cutting change to a file owned
   by `AdminAuthStore`). Every writer is background/admin-thread, so a busy-timeout
   wait never reaches a public request thread.
4. **Public request path touches no DB:** the handler (subtask 03) only validates
   + enqueues a self-contained `TrackingIngestItem`. All normalize/score/coarsen/
   hash/resolve/persist work is on the worker thread.
5. **Admin disabled ⇒ tracking off (not fatal):** `--fingerprint-tracking-enabled`
   without `--admin-enabled` **forces tracking off with a clear startup message**;
   the public server still starts. The non-default salt is already required
   fatally by admin mode, so a tracking writer always has a usable
   `IdentityHasher`; as belt-and-suspenders the worker refuses to construct (forced
   off + message) if `usable()` is somehow `false`. No message logs the salt. When
   off, the endpoints answer like an unmatched route and the worker is never
   constructed.
6. **In-memory composition:** the worker depends on the ports, so tests wire it
   over the in-memory identity repositories (no connection/busy_timeout). The
   running server's admin store is always SQLite, so this path is test-only.

## Pinned limits (canonical)

Every bound the threat model requires, with the conservative default and the flag
(if configurable). Values are chosen to sit below the analytics pipeline's sizing
(queue 1024, batch 128) so a tracking flood can never out-compete admin writes on
the shared `admin_auth.db` (D5 / T-207), and below `max_request_body_bytes`
(65536) for the body cap (G6 / T-209). This table is the single source of truth;
subtasks 01 and 03 reference it.

| # | Concern | Default | Flag / constant | Threat-model ref |
|---|---------|---------|-----------------|------------------|
| 1 | Tracking queue capacity (items) | `512` | `--fingerprint-tracking-queue-capacity` | G6 / T-209 |
| 2 | Worker drain batch size (rows/txn) | `32` | `--fingerprint-tracking-batch-size` | D5 / T-207 |
| 3 | Worker drain interval (write-rate bound) | `500 ms` (`<= 64 rows/s`) | `--fingerprint-tracking-flush-interval-ms` | D5 / G7 / T-207 |
| 4 | Worker SQLite `busy_timeout` | `250 ms` | `--fingerprint-tracking-busy-timeout-ms` | D5 / G7 / T-207 |
| 5 | Worker bounded retry | `1` attempt, `100 ms` backoff | fixed constant | D5 / T-207 |
| 6 | Tracking-route Beast `body_limit` | `16384` bytes | `--fingerprint-tracking-max-body-bytes` | G6 / T-209 |
| 7 | JSON max nesting depth | `32` | fixed constant (normalizer) | G6 / T-209 |
| 8 | JSON max token count | `1024` | fixed constant (normalizer) | G6 / T-209 |
| 9 | Max persisted signals per event | `64` | fixed constant (normalizer) | T-205 |
| 10 | Per-peer throttle limit | `60` | `--fingerprint-tracking-rate-limit` | D4 / T-210 |
| 11 | Per-peer throttle window | `60 s` | `--fingerprint-tracking-window-seconds` | D4 / T-210 |
| 12 | `referrer_bounded` length cap | `256` bytes | fixed constant | G4 / T-212 |
| 13 | `signal_value_bounded` length cap | `128` bytes | fixed constant | G4 / T-205 |
| 14 | Transient `user_agent` cap (never stored) | `512` bytes | fixed constant | T-211 |
| 15 | Stored `provider` value | allowlist `noop`/`thumbmark`/`fingerprint_pro` | fixed set | G4 / T-212 |
| 16 | Slug | existing `isValidSlug` grammar | n/a | T-209 |

Validation of configurable values at parse time (subtask 01): capacity `> 0`;
`0 < batch-size <= capacity`; flush-interval `> 0`; busy_timeout `> 0`;
`0 < max-body-bytes <= max_request_body_bytes`. The deliberately short
busy_timeout (250 ms) plus the single-attempt retry means the worker **yields the
single-writer lock quickly and drops under contention** rather than starving admin
login/session/audit writes (D5).

## Files to add

```text
include/url_shortener/tracking/bounded_tracking_queue.hpp
include/url_shortener/tracking/tracking_ingest_worker.hpp
src/tracking/bounded_tracking_queue.cpp
src/tracking/tracking_ingest_worker.cpp
```

Both `.cpp` are added to `TRACKING_SOURCES` in `sources.cmake`.

## Files to modify

```text
src/main.cpp                                              # construct identity store, writer repos, queue, worker; force-off gate + log; inject service into the public router
include/url_shortener/http/http_server.hpp               # optional tracking::TrackingIngestService* ctor param (defaults null)
include/url_shortener/http/router_builder.hpp (+ .cpp)    # thread the optional service into the public tracking routes
include/url_shortener/admin/service/admin_analytics_service.hpp (+ .cpp)   # AND --fingerprint-tracking-enabled into tracking.available
```

(`src/cli_parser.cpp` needs no new fatal rule: the non-default-salt requirement
is already enforced by admin mode, and the admin-disabled case is a force-off at
wiring time, not a parse error.)

## Types and signatures (described, project style — `bool`/`optional` + `*error`, snake_case)

- `tracking::BoundedTrackingQueue` (mirrors `analytics::BoundedClickEventQueue`):
  `explicit BoundedTrackingQueue(std::size_t capacity)`;
  `EnqueueResult try_enqueue(TrackingIngestItem item) noexcept` (move-in,
  drop-on-overflow, swallows a move throw like the analytics queue);
  `bool try_dequeue(TrackingIngestItem& out) noexcept`;
  `bool wait_dequeue(TrackingIngestItem& out, std::chrono::milliseconds timeout) noexcept`;
  `void notify_stop() noexcept`; `QueueStats get_stats() const noexcept`. Mutex +
  `std::deque`; every method thread-safe; the item is moved across the boundary
  (never a view into a request buffer).
- `tracking::TrackingIngestWorker`: owns the drain thread. Constructor borrows (by
  reference, each must outlive the worker): the `BoundedTrackingQueue`, the four
  identity write ports (`IVisitorProfileRepository&`, `IFingerprintRepository&`,
  `IIpAddressRepository&`, `ITrackingEventRepository&`), the
  `analytics::IdentityHasher&`, the `FingerprintNormalizer&`, the
  `SuspicionAnalyzer&`/`RiskScore&`, an `app::ILinkStore&` (public link store, for
  best-effort slug→link_id resolution), the `IClock&`, and a `Logger`. Methods:
  `void start()` / `void stop()` / `State state() const noexcept` /
  `void flush_once()` (drains one batch synchronously, test seam — same shape as
  `AnalyticsWorker::FlushOnce`). The destructor calls `stop()` (joins the thread).
  **Batched, rate-bounded drain (D5 / G7 / T-207):** each cycle the worker drains
  **at most `batch-size` (32)** items into one write transaction, sleeps/waits the
  **`flush-interval` (500 ms)** before the next cycle (bounding the write rate to
  `<= 64 rows/s` at defaults), and opens its own SQLite session with a short
  **`busy_timeout` (250 ms)**. A write that hits the single-writer lock retries at
  most **once** (100 ms backoff) and then **drops the batch** rather than blocking
  — so admin login/session/`admin_audit_log` writes always make progress; tracking
  yields the lock. The `BoundedTrackingQueue` capacity (**512**), the batch size,
  the flush interval, and the busy_timeout all come from
  `ServerConfig::fingerprint` (subtask 01 flags); the retry count and backoff are
  fixed constants.
- Per-item processing (`flush_once` internals, described): for each dequeued
  `TrackingIngestItem`:
  1. best-effort resolve the slug against `ILinkStore`; **drop** the item if the
     slug does not resolve (no identity-graph pollution); set `link_id` when known.
  2. normalize the raw provider payload via `FingerprintNormalizer` →
     `ClientFingerprintEnvelope`/`FingerprintSignals` (the one place provider JSON
     is parsed, contract C1); drop on a normalize failure.
  3. coarsen the peer IP (`IdentityHasher::coarsenIp`) and compute the three
     domain-separated hashes (`IdentityHasher::hash(Kind, value)`) **from the raw
     values the worker holds**, never from any client-sent field (G1 / T-206):
     `visitor_id_hash` = `hash(Visitor, envelope.visitor_id_value)`,
     `fingerprint_hash` = `hash(Fingerprint, envelope.fingerprint_value)`,
     `ip_hash` = `hash(Ip, coarsenIp(peer))`. The envelope carries no `*_hash`
     field (subtask 01 rename), so there is nothing client-supplied that could
     become a join key; two posts collide **only** because the server HMAC of
     their raw values matches. If `IdentityHasher::usable()` is `false`, the worker
     was never constructed (startup gate), so this is a hard invariant, not a
     per-item branch.
  4. assemble the `SuspicionContext` (subtask 02) from the fingerprint envelope +
     the stores' pre-event counters (read once) + the bounded recent-window figures;
     run `SuspicionAnalyzer`/`RiskScore` → `risk_score`/`risk_level`/`risk_reasons[]`.
  5. upsert the identity rows keyed by their HMAC join keys and mint surrogate ids
     via `storage::generateIdentityId` for new rows: `IVisitorProfileRepository::Upsert`
     + `BumpCounters` (additive deltas only — `known_fingerprint_count`,
     `known_ip_count`, `redirect_count`, optional `regeneration_attempt_count`,
     `last_seen_at`); `IFingerprintRepository::Upsert` + `AppendSignal` (one row per
     allowlisted signal) + `RecordRegeneration` when a regeneration was detected;
     `IIpAddressRepository::Upsert`; then `ITrackingEventRepository::Insert` of the
     join row (`slug`, `link_id`, the three surrogate ids, `risk_score`,
     `risk_level`, origin-only `referrer_bounded`, `occurred_at`).
     **Ingest-time string hardening (G4 / T-212, binding):** at write the worker
     sets `provider` **only** from the allowlisted/configured set
     (`noop`/`thumbmark`/`fingerprint_pro`) — any other provider claim is
     normalized to the configured provider or the event is dropped, never a free
     client string; `referrer_bounded` is `ReduceReferrer` (origin-only) +
     `StripControl` + length-capped to **256 bytes**; every stored
     `signal_value_bounded` is `StripControl` + length-capped to **128 bytes**
     (T-205). No UA column is added to any table — the UA is transient (used only
     for the `ua_client_hint_inconsistency` rule, capped at 512 bytes in memory)
     and never stored.
  6. the `current_risk_*` columns are written from the analyzer output via `Upsert`;
     no client value ever sets them (T-180).
  Every step is best-effort: a backend failure is logged (values-free) + counted
  via metrics and the item is dropped; nothing is thrown, nothing retried past the
  analytics-style bounded retry, and nothing surfaces to any request.
- `analytics.overview` availability: `AdminAnalyticsService` gains the
  `--fingerprint-tracking-enabled` flag (constructor field or setter) and returns
  `tracking_available = tracking_enabled && IAdminAnalyticsRepository::isTrackingAvailable(...)`.
  The repository `isTrackingAvailable` probe (cheap indexed `EXISTS`) is unchanged.

## Requirements

1. **Startup gate (force-off, `src/main.cpp`).** `--fingerprint-tracking-enabled`
   without `--admin-enabled` **forces tracking off** with a clear startup log line;
   the public server still starts. If (belt-and-suspenders) the
   `IdentityHasher::usable()` check fails in admin mode, the worker refuses to
   construct and tracking is likewise forced off with a message. No message logs
   the salt. The non-default-salt requirement itself is already fatal in admin
   mode (existing), so there is no new fatal rule here.
2. **Wiring order (`src/main.cpp`).** When `config.admin.enabled &&
   config.fingerprint.tracking_enabled`: construct the `AdminAuthStore` + identity
   schema (reuse the existing `admin_store`), the writer-dedicated SQL identity
   repos (own connections, `busy_timeout`), the `IdentityHasher`, the
   `BoundedTrackingQueue`, the `TrackingIngestWorker` (`start()`ed), and the
   `TrackingIngestService` over the queue — **before** `HttpServer` is
   constructed, and inject a `tracking::TrackingIngestService*` into the public
   `HttpServer`/`RouterBuilder` (null when tracking is off). The admin listener
   block reuses the same `admin_store`. Lifetime: the worker is declared so its
   destructor (`stop()`, thread join) runs before the repos/queue it borrows are
   destroyed.
3. **Isolation.** The worker thread is the only thing that opens/holds the write
   connections; the public `io_context` threads never do. No new method is added to
   the redirect-path `IClickEventRepository`. `commands__80_redirect_isolation_test`
   stays green.
4. **Hash-only + secrets.** No raw IP, raw fingerprint component, provider raw
   JSON, or the Fingerprint Pro API key is ever persisted or logged. The peer IP is
   coarsened before hashing; only coarse `ip_coarse` + `ip_hash`(over coarse) are
   stored. The identity salt and its subkeys are never logged/serialized.
5. **Availability conjunct.** `tracking.available` is `true` **only** when tracking
   is enabled AND at least one `tracking_event` row exists (ruling 7); a backend
   probe failure degrades to `false` (never fails the overview).

## Constraints

- Reuse the analytics queue+worker **pattern**; do not reuse the `AnalyticsWorker`
  instance or route tracking items through `BoundedClickEventQueue`.
- The optional `TrackingIngestService*` on `HttpServer`/`RouterBuilder` defaults to
  `nullptr`, preserving every existing call site and the public HTTP API; this is
  the full migration path for the touched components (`HttpServer`, `RouterBuilder`,
  `main.cpp`, `AdminAnalyticsService`, `cli_parser`).
- C++17 only; Doxygen completeness and `.clang-tidy`/`.clang-format` per CLAUDE.md.

## Backend chore (from the Task 07.0 close review, low)

`SqlAdminAuditRepository::append` computes the next `seq` with
`(SELECT COALESCE(MAX(seq), 0) + 1 FROM admin_audit_log)` per append
(`src/storage/sql/sql_admin_audit_repository.cpp:248`). The existing index is
composite on `(occurred_at, seq)`, which cannot answer `MAX(seq)` without a scan,
so under the new tracking-driven write pressure on the shared `admin_auth.db`
every audit append pays an unindexed full-table `MAX`. **Chore:** make `MAX(seq)`
O(log n) — add a dedicated index on `seq` alone (idempotent
`CREATE INDEX IF NOT EXISTS`, both dialects), **or** keep an in-memory monotonic
counter seeded once at open (as the in-memory repo already does via `next_id_`).
This keeps the audit path cheap so it is never the bottleneck when tracking is
flooding the writer (ties to D5 / T-207). Low priority; no behavior change, only
append cost. No cross-component contract changes (the `IAdminAuditRepository`
signature is unchanged); the affected component is `SqlAdminAuditRepository` only.

## Security requirements

Standing requirements from the Task 06.0 threat model that bind this subtask:

- **[1 / T-206]** Worker computes every `*_hash` via `IdentityHasher::hash` from
  raw values; no client `*_hash` is ever a key (step 3).
- **[2 / T-211 / T-169]** Peer IP coarsened before hashing; only `ip_coarse` +
  `ip_hash`(over coarse) stored; no raw IP / UA / payload / visitor id / salt /
  subkey / API key persisted, logged, serialized, in a metric label, or in an
  error — on any path (success, drop, normalize-fail, backend-fail).
- **[5 / T-180]** `current_risk_*` and every `*_count` written only from analyzer
  output via `Upsert`/`BumpCounters` (additive deltas); never a client value.
- **[6 / T-212 / G4]** `provider` from the allowlisted set; `referrer_bounded`
  origin-only + `StripControl` + 256-byte cap; every stored string
  `StripControl`+capped; no UA column (step 5).
- **[7 / T-207 / D5]** Batched, rate-bounded drain with a short `busy_timeout`;
  tracking drops under contention so admin login/session/audit writes make
  progress (required test `admin__27`).
- **[8 / T-209 / G6]** `BoundedTrackingQueue` capacity pinned (512);
  drop-on-overflow; normalizer bounds JSON nesting depth (32) and token count
  (1024).
- **[10 / T-208]** Identity-row growth bounded by throttle + bounded queue +
  batched worker + retention; a non-resolving slug is dropped (never stored).
- **[11 / T-217 / T-177]** Tracking defaults off; enabling without
  `--admin-enabled` forces off with a salt-free message; worker refuses to
  construct if `usable()` is false; disabled endpoints answer unmatched; no
  message logs the salt.
- **[12 / T-218]** Redirect fast path byte-for-byte unchanged; no new method on
  `IClickEventRepository`; the `io_context` thread opens no DB and resolves no peer
  for tracking; `commands__80` stays green.
- **[13 / T-213]** Anonymous ingest is unaudited by design; count-only ingest
  metrics (accepted / dropped / overflow / normalize-fail) make a flood observable
  without PII (accepted residual).

## Tests (reserved stems; see subtask 05 for the full matrix)

- `tests/unit/admin/39_tracking_queue_semantics_test.cpp` — `admin__39`: queue
  drop-on-overflow, move semantics, thread-safe enqueue/dequeue.
- `tests/unit/admin/40_tracking_ingest_worker_test.cpp` — `admin__40`: `flush_once`
  over in-memory identity repos produces the expected rows; slug that does not
  resolve is dropped; `current_risk_*` set from the analyzer, never a client value.
- `tests/unit/admin/41_tracking_availability_conjunct_test.cpp` — `admin__41`:
  `tracking.available` is `false` when disabled even with rows, `true` only when
  enabled AND ≥1 row.
- `tests/unit/admin/42_tracking_gating_startup_test.cpp` — `admin__42`: enabling
  tracking without `--admin-enabled` forces tracking off (server still starts, a
  salt-free message is emitted, the endpoints answer unmatched); with admin + an
  unusable salt the worker refuses to construct (forced off).
- `tests/unit/admin/43_tracking_identity_hashing_test.cpp` — `admin__43`
  (G1 / T-206): a payload carrying `fingerprint_hash` / `visitor_id_hash` /
  `ip_hash` has those fields **ignored**; the stored hash equals
  `HMAC(subkey, raw value)`; two posts with the same raw value collide only via
  the server HMAC, not because the client asserted a key.
- `tests/unit/admin/44_tracking_string_hardening_test.cpp` — `admin__44`
  (G4 / T-212): a `referrer` / `provider` / signal value of
  `<img src=x onerror=…>`, `=HYPERLINK(...)`, and control bytes is stored
  origin-only / allowlisted / `StripControl`-ed and length-capped (256 / 128); no
  UA column exists on any table.
- `tests/unit/admin/45_tracking_log_pii_scan_test.cpp` — `admin__45`
  (T-211): across accept, drop-overflow, normalize-fail, and backend-fail paths no
  raw IP / UA / provider payload / visitor id / salt / API key appears in any log
  line, metric label, or error body; ingest metrics are count-only.
- `tests/integration/admin/27_tracking_flood_vs_admin_login_test.cpp` —
  `admin__27` (integration, D5 / T-207, **required**): with the
  `BoundedTrackingQueue` saturated and the worker writing continuously to the real
  SQLite `admin_auth.db`, an admin login over the admin listener still succeeds
  within a bounded time and its `auth_audit_log` / `admin_audit_log` row is
  persisted — proving tracking drops under contention and never starves auth.
- `tests/integration/admin/28_identity_db_file_mode_test.cpp` — `admin__28`
  (integration, **required**): after `SqlIdentitySchema::Bootstrap` **and** after
  tracking writes, `<admin-data-dir>/admin_auth.db` is still mode **0600** inside a
  **0700** data directory (POSIX; the file-mode invariant is not relaxed by the
  worker's own connection or by schema bootstrap).
- `tests/integration/admin/26_tracking_write_lights_up_reads_test.cpp` —
  `admin__26` (integration): a tracking POST on the public listener populates the
  identity tables so `visitor.list`/`analytics.overview` on the admin listener read
  non-zero, over the real SQLite admin store.
- `tests/contract/admin/04_tracking_event_write_contract.cpp` — `admin__04`
  (contract): the `ITrackingEventRepository::Insert` + identity `Upsert`/`BumpCounters`
  write path runs identically on in-memory + SQLite, and every stored
  `tracking_event` row carries the fields the explorer related-lists read (slug,
  occurred_at, risk_level, origin-only referrer, visitor/fingerprint/ip surrogate
  links).
- `tests/e2e/scripts/` section **36**: tracking-enabled end-to-end (public POST →
  admin dashboard non-zero), POSIX shell.

## Success criteria

- [ ] A public tracking POST results in `tracking_event` + identity rows via the
      worker thread, with the public request thread never opening `admin_auth.db`.
- [ ] Tracking enabled without admin forces tracking off with a salt-free startup
      message (the public server still starts); with admin + an unusable salt the
      worker refuses to construct.
- [ ] `tracking.available` = enabled AND ≥1 row.
- [ ] `commands__80_redirect_isolation_test` and the subtask-05 isolation test stay
      green; the redirect path and `IClickEventRepository` are unchanged.
- [ ] No raw IP / component / provider JSON / API key / salt is persisted or
      logged (secret-scan pass).
