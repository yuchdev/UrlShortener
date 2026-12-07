# Fingerprinting and Tracking

The fingerprint subsystem (`src/fingerprint/`, `src/tracking/`) provides
visitor identity and risk scoring for the admin console. It is off by default
and requires the admin console to be enabled.

For design rationale see
[ADR 0004 §10](../adr/0004-admin-console-reconciliation.md#10-fingerprinting-and-public-tracking).

## Provider abstraction

`fingerprint::IFingerprintProvider` is the single interface for all providers.
Provider-specific JSON parsing is confined to `FingerprintNormalizer`, which
yields a `ClientFingerprintEnvelope` / `FingerprintSignals` pair. No raw
provider JSON escapes the normalizer.

| Provider | Flag value | Description |
|---|---|---|
| `NoopFingerprintProvider` | `noop` (default) | No provider-side verification; identity is client-reported and its confidence is capped at 0. Suitable for minimal deployments and tests. |
| `ThumbmarkProvider` | `thumbmark` | For ThumbmarkJS client signals. The local/dev fallback. Client-reported, so its confidence is capped at 0.5. |
| `FingerprintProProvider` | `fingerprint_pro` | The seam for server-side verification. **Fixture-only in this release**: the only `IFingerprintProClient` implementation is the test fixture, there is no live outbound HTTP call, and the running server treats a `fingerprint_pro` payload as unverified (capped like `thumbmark`). |

`FingerprintJsOssProvider` was dropped (see [ADR 0004](../adr/0004-admin-console-reconciliation.md)).

### Fingerprint Pro seam

`fingerprint::IFingerprintProClient` is an injected interface with one method
(`verify`): take a provider request id and return a normalized verification
result or an error. The only implementation is `FixtureFingerprintProClient`,
which is **test-only** (`tests/unit/fingerprint/support/`) and loads its data
from `tests/fixtures/fingerprints/`; nothing in the server binary constructs a
Pro client. A real HTTP client is a future extension; it is **not built in
this release**.

The test `fingerprint__06_fingerprint_pro_no_egress_test` asserts that the
fingerprint module contains no outbound network code.

## Configuration

### Flags and environment

| Flag | Env | Default | Meaning |
|---|---|---|---|
| `--fingerprint-tracking-enabled` | — | `false` | Enable the public tracking endpoints. Has effect only with `--admin-enabled`. |
| `--fingerprint-provider` | — | `noop` | Provider: `noop`, `thumbmark`, or `fingerprint_pro`. |
| — | `URL_SHORTENER_FINGERPRINT_PRO_API_KEY` | _(unset)_ | Fingerprint Pro API key. **Secret**; never logged, never in `system.info`. |
| `--fingerprint-risk-medium` | — | `25` | Risk score at/above which the level is `medium`. |
| `--fingerprint-risk-high` | — | `50` | Risk score at/above which the level is `high`. |
| `--fingerprint-risk-critical` | — | `75` | Risk score at/above which the level is `critical`. The three must satisfy medium ≤ high ≤ critical ≤ 100. |
| `--fingerprint-tracking-rate-limit` | — | `60` | Max accepted tracking POSTs per peer per window. |
| `--fingerprint-tracking-window-seconds` | — | `60` | Per-peer throttle window (must be > 0). |
| `--fingerprint-tracking-max-body-bytes` | — | `16384` | Tracking body cap (must be > 0 and ≤ `--max-request-body-bytes`). |
| `--fingerprint-tracking-queue-capacity` | — | `512` | Bounded ingest queue capacity (drop-on-overflow; must be > 0). |
| `--fingerprint-tracking-batch-size` | — | `32` | Worker drain batch size per write transaction (must be > 0 and ≤ the queue capacity). |
| `--fingerprint-tracking-flush-interval-ms` | — | `500` | Worker drain cadence in ms (must be > 0). |
| `--fingerprint-tracking-busy-timeout-ms` | — | `250` | SQLite `PRAGMA busy_timeout` on the tracking worker's connection (must be > 0). |

Enabling `--fingerprint-tracking-enabled` without `--admin-enabled` forces
tracking off at startup with a `tracking_forced_off` warning; the server still
starts.

The API key is read only from the environment variable and is never logged or
included in `system.info`. The `privacy.fingerprint_provider` field in
`system.info` reports the normalised provider name.

## Public tracking endpoints

Two ingest endpoints on the **public** listener are added when both
`--admin-enabled` and `--fingerprint-tracking-enabled` are `true` with a
usable `URL_SHORTENER_ANALYTICS_HASH_SALT`:

| Route | Purpose |
|---|---|
| `POST /api/v1/tracking/fingerprint` | Receives a ThumbmarkJS or Fingerprint Pro client payload. |
| `POST /api/v1/tracking/redirect-beacon` | Receives a late `sendBeacon()`/`fetch(keepalive)` after a redirect. |

Both routes:

- Enforce `Content-Type: application/json` (`415`) and the body-size cap
  (`413`) first.
- Check `Sec-GPC: 1` and `DNT: 1` headers **before** body validation and
  throttling. Either header causes an immediate `204` with no data stored and
  no throttle budget spent.
- Validate the slug grammar, the optional `provider` (one of the three known
  names) and the optional `collected_at` (a JSON integer of epoch seconds, at
  most 31 days old and 1 day ahead); a failure is `400 invalid_request`.
- Rate-limit by TCP peer only (no forwarded headers trusted); over budget is
  `429`.
- Enqueue a `TrackingIngestItem` (drop-on-overflow). The handler does no
  hashing, normalization or database work; the worker does.
- Return `204` for accepted, GPC/DNT drop, and queue overflow alike — these
  cases are indistinguishable to the caller.

**The redirect path (`GET /{slug}`, `GET /r/{slug}`) is untouched.** There is
no redirect interstitial; fingerprints arrive only via the separate tracking
endpoints.

## Write pipeline

The public handler does no database work. A `TrackingIngestWorker` on its own
dedicated thread drains the queue in bounded batches (default 32 rows, 500 ms
interval) and writes to the identity tables in `admin_auth.db` via the
`IVisitorProfileRepository`, `IFingerprintRepository`, `IIpAddressRepository`,
and `ITrackingEventRepository` ports.

Under sustained load (a batch that filled completely), the worker waits
`max(flush_interval, 250 ms)` before the next batch to yield the SQLite
single-writer lock and avoid starving admin login writes; otherwise it waits
the configured interval. This bound is pinned by
`admin__47_tracking_worker_rate_bound_test`.

Events whose slug does not resolve to a live link are dropped (no identity
graph pollution from arbitrary posts).

## Signal normalizer

`FingerprintNormalizer` accepts a fixed allowlist of 18 signal names:

`browser_family`, `browser_major_version`, `os_family`, `device_class`,
`confidence`, `bot`, `incognito`, `vpn`, `proxy`, `tor`, `relay`,
`datacenter`, `tampering`, `tampering_confidence`, `anomaly_score`,
`anti_detect_browser`, `virtual_machine`, `developer_tools`.

No raw provider JSON (canvas hash, audio fingerprint, font list, WebGL blob)
is ever stored. Signal values are length-bounded. The normalizer is capped at
depth 32, 1024 tokens, 64 signals, and 128-byte values.

## Risk scoring

`SuspicionAnalyzer` scores every fingerprint against stored counters. Output is
a `risk_score` (0-100), `risk_level` (`low`/`medium`/`high`/`critical`; `low`
is everything below the medium threshold), and a list of reason codes.

Cap on client-reported identity: an identity that is not verified server-side
(in this release: every identity, whatever provider name it carries) cannot
reach `critical` without a server-observed reason. The cap is keyed on
server-side verification status, not on the provider name the client claims.

Thresholds: `medium` ≥ 25, `high` ≥ 50, `critical` ≥ 75 (all configurable).

Analyzer inputs come from stored counters (`known_fingerprint_count ≥ 5`,
`known_ip_count ≥ 5`, `regeneration_attempt_count ≥ 3`,
`redirect_count ≥ 50`).

## Public tracker bundle

`web/tracker/` is a minimal TypeScript bundle wrapping ThumbmarkJS 1.13.0
(pinned by exact version and lockfile integrity). It honours GPC/DNT, uses no
browser storage, sends only the allowlisted signals, and sends no `visitor_id`
or `confidence`.

**The bundle is built and tested but not deployed in this milestone.** The
server serves no tracker asset and no public page embeds it. Identity data
arrives only when an operator embeds the bundle on a first-party page.

Before deploying the tracker, the following must be in place:

- A serving route on the same origin as the tracking endpoints.
- A strict Content Security Policy:
  `default-src 'none'; script-src 'self'; connect-src 'self'`.
- A recorded lawful basis for collecting browser fingerprints.
- An SRI hash in the `<script>` tag if the bundle is ever served from a
  separate static host (none is emitted while nothing serves the bundle).

To build the tracker:

```bash
cd web/tracker
npm install
npm run build        # outputs the single file web/tracker/dist/tracker.js
npm test             # vitest run (72 tests at milestone close)
```
