# Task 06.0 - Fingerprint Provider and Suspicion Analyzer

> Amended 2026-12-04 against the as-built Task 05.0 identity store and the
> tracking write-path ruling ([ADR 0004 §10](/docs/adr/0004-admin-console-reconciliation.md),
> amended 2026-12-04).

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ✅ Complete

## Scope

Implement the `IFingerprintProvider` abstraction for fingerprint collection, the
deterministic `SuspicionAnalyzer`/`RiskScore` engine, the **public,
unauthenticated tracking ingest handlers** (`POST /api/v1/tracking/fingerprint`
and `/redirect-beacon`), and the **off-`io_context` write pipeline** that turns a
tracking POST into rows in the Task 05.0 identity/tracking tables
(`visitor_profile` / `fingerprint` / `fingerprint_signal` /
`fingerprint_regeneration_event` / `ip_address` / `tracking_event`). This task
turns the zero/empty risk and distinct-count fields left by tasks 03.0-05.0 into
real data — see [plan.md - Shared contract C1](/docs/roadmap/0002-admin_console/plan.md),
[ADR 0004 §10/§12](/docs/adr/0004-admin-console-reconciliation.md), and
[plan.md - Dependency graph](/docs/roadmap/0002-admin_console/plan.md).

Production provider: Fingerprint Pro (fixtures only this run, behind
`IFingerprintProClient`). Single fallback: **ThumbmarkJS** (FingerprintJS OSS
dropped). There is **no external network call** from the server or the console in
this milestone: Fingerprint Pro verification is the injected `IFingerprintProClient`
seam with a **fixture-backed fake** only (the real `HttpFingerprintProClient` is a
future seam, off by default; there is no outbound HTTP client in the codebase).
The browser tracker ships only ThumbmarkJS, vendored and pinned (lockfile/SRI)
into a first-party `web/tracker/` bundle — no third-party fingerprinting SDK is
loaded. **The tracker is built and tested but NOT deployed this milestone (D3):**
the server serves no tracker asset and no public HTML page embeds it. Identity
data arrives **only** when an operator chooses to embed this bundle on a
first-party page of their own; such a page must set the CSP
`default-src 'none'; script-src 'self'; connect-src 'self'`. (The earlier claim
that the tracker is served "under the console's strict CSP" is withdrawn — the
console is the loopback admin SPA anonymous visitors never load, and with the
interstitial dropped there is no public host page this milestone.) See the
["Why Fingerprint Pro" note](/docs/roadmap/0002-admin_console/status.md) for the
rationale and what is deliberately *not* built here.

**Depends on:** task 05.0 (the hash-only identity/tracking schema `007_admin_identity`,
the six repositories with their **write** methods — `Upsert`/`BumpCounters`/
`AppendSignal`/`RecordRegeneration`/`Insert` —, `analytics::IdentityHasher`,
`storage::generateIdentityId`, and the `IdentityRetentionJob`). This task is the
**only** writer of those tables. The tracking handlers are registered in the
**public** `RouteRegistry` (not the admin listener, not registry commands). The
redirect fast path is untouched: no `enhanced_analytics` interstitial, no
`fingerprinting.mode`.

## As-built facts this task writes into (do not re-derive)

- The identity/tracking tables live in the admin auth database
  (`<admin-data-dir>/admin_auth.db`, `0600`), bootstrapped by
  `storage::sql::SqlIdentitySchema::Bootstrap` **only** when `--admin-enabled`
  (`src/main.cpp`). The schema, surrogate-id grammar (`^[0-9a-f]{32}$`,
  `storage::isValidIdentityId`/`generateIdentityId`), the fixed
  `fingerprint_signal.signal_name` allowlist (18 names, [ADR 0004 §12](/docs/adr/0004-admin-console-reconciliation.md)),
  and the coarse-IP + domain-separated hashing (`analytics::IdentityHasher`) are
  **fixed** by task 05.0 and reused verbatim.
- Writes reach the store **off** the public `io_context` via a dedicated
  `tracking::BoundedTrackingQueue` + `tracking::TrackingIngestWorker` (modelled on
  `BoundedClickEventQueue` + `AnalyticsWorker`, **not** the same instance). The
  worker owns its own SQLite connection (single-writer + `busy_timeout`, no WAL).
  The public request path never opens or touches `admin_auth.db`. See
  [ADR 0004 §10 (amended 2026-12-04)](/docs/adr/0004-admin-console-reconciliation.md).
- `IdentityHasher::usable()` is `false` for the default/empty salt and every
  `hash()` then returns empty; the writer must refuse to enable in that case.

## Subtasks

| # | Document | Category | Status | Blocks |
|---|----------|----------|--------|--------|
| 01 | [Backend provider abstraction](01-backend-provider-abstraction.md) | Backend | ✅ Complete | 02, 03 |
| 02 | [Backend suspicion analyzer](02-backend-suspicion-analyzer.md) | Backend | ✅ Complete | 03 |
| 03 | [Backend tracking endpoints and ingest service](03-backend-tracking-endpoints.md) | Backend | ✅ Complete | 06 |
| 04 | [Frontend public tracker](04-frontend-public-tracker.md) | Frontend | ✅ Complete | 05 |
| 06 | [Backend tracking write pipeline, wiring, and availability](06-backend-tracking-write-pipeline.md) | Backend | ✅ Complete | 05 |
| 05 | [Tests and fixtures](05-tests-and-fixtures.md) | Tests | ✅ Complete | none |

**Execution order:** `01 → 02 → 03 → 06 → 04 → 05` (subtask 05, tests, runs
last; 06 — the write pipeline + `main.cpp` wiring + availability conjunct — is
split out of the original subtask 03 because it is the load-bearing cross-task
seam and deserves its own spec. Numbering is kept stable: no existing file is
renumbered.)

## Key constraints

- **Hashes only, no raw identity data.** No raw IP, raw fingerprint component, or
  raw visitor identifier is stored or returned. IPs are coarsened (IPv4 `/24`,
  IPv6 `/48`) **before** hashing; the three hash kinds are domain-separated via
  `analytics::IdentityHasher`. Any identity hashing refuses the default/empty
  `URL_SHORTENER_ANALYTICS_HASH_SALT` (the tracking writer is inert without a real
  salt and fails loudly at startup, never logging the salt). Console responses
  carry surrogate ids only — no key ending in `_hash`, no 64-hex value (owned and
  enforced by task 05.0's read surface; this task must not write anything that
  would make those reads leak one).
- **Redirect fast path untouched.** The tracking endpoints are their own public
  resource family; the redirect handlers (`GET /{slug}`, `/r/{slug}`) gain no
  synchronous work, no new command-layer includes, and no latency. Tracking is
  best-effort, non-blocking, drop-on-overflow; its failure never changes a
  redirect response (`commands__80_redirect_isolation_test` and subtask 05's
  public-listener isolation test stay green).
- **Fingerprint signals: fixed allowlist.** The 18 `signal_name` values in
  [ADR 0004 §12](/docs/adr/0004-admin-console-reconciliation.md) are the only ones
  ever stored; values are bounded and control-stripped at WRITE time by the
  normalizer; anything else is dropped, never persisted. No free-form component
  blob or provider raw JSON ever reaches storage.
- **Risk/counters are server-side only.** `risk_score`/`risk_level`, the
  `current_risk_*` columns, and every `*_count` are computed by `SuspicionAnalyzer`
  / the writer; no command or request field may set them. Counters go through
  `IVisitorProfileRepository::BumpCounters` (additive deltas), never a
  read-modify-write from a client value (T-180).
- **Tracking requires admin.** `--fingerprint-tracking-enabled` has effect only
  with `--admin-enabled`; without it tracking is **forced off with a clear startup
  message** (the public server still starts). The non-default identity salt is
  already required (fatally) by admin mode, so a tracking writer always has a
  usable salt; the message never logs the salt. `tracking.available` = tracking
  enabled AND ≥1 tracking row; this task adds the enabled conjunct to the
  `analytics.overview` availability signal.
- **Provider boundary (contract C1).** Provider-specific raw JSON must never leak
  past `FingerprintNormalizer`; everything is normalized into
  `ClientFingerprintEnvelope`/`FingerprintSignals` first. FingerprintJS OSS is
  dropped; Fingerprint Pro verification is the injected `IFingerprintProClient`
  fixture seam (real HTTP off by default).
- **Config is `ServerConfig`/CLI/env** (no `fingerprinting:` YAML, no `mode`); the
  Fingerprint Pro API key is a secret from env, never logged or in `system.info`.
- **`SuspicionAnalyzer` is deterministic;** risk thresholds come from
  `--fingerprint-risk-medium/-high/-critical`, not hardcoded.
- **Tables are off the `db.*` allowlist** (task 05.0 added the six names to
  `k_forbidden_names`); this task registers no new `ITableSource`.
- **Consent / GPC / DNT (D2).** The tracker honors `Sec-GPC: 1` and `DNT: 1`
  (collects nothing, sends no beacon) and persists no stable identifier in browser
  storage. Server-side backstop: a tracking POST carrying `Sec-GPC: 1` or
  `DNT: 1` is accepted with the normal `202`/`204` response and dropped before
  enqueue. The hash-only + 90-day retention + no-per-subject-purge posture is the
  documented privacy basis (subtask 04, subtask 03).
- **Pinned bounds.** Every ingest/worker bound — queue capacity (512), batch size
  (32), drain interval (500 ms), `busy_timeout` (250 ms), route body limit (16384),
  JSON nesting (32) / token (1024) caps, per-peer throttle (60/60 s), and the
  `referrer`/signal/UA length caps (256/128/512) — is pinned in the canonical table
  in [subtask 06](06-backend-tracking-write-pipeline.md#pinned-limits-canonical).
  Conservative, below the analytics pipeline's sizing, so a tracking flood never
  out-competes admin writes (D5).
