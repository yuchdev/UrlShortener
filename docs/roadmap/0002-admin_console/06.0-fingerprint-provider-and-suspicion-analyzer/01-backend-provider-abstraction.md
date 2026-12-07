# 01 - Backend Provider Abstraction

> Amended 2026-12-02 per ADR 0004 (superseded design replaced); amended
> 2026-12-04 to align the normalized signal set with the as-built
> `fingerprint_signal` allowlist and `analytics::IdentityHasher`.

**Parent task:** 06.0 Fingerprint Provider and Suspicion Analyzer
**State:** ✅ Complete
**Depends on:** task 05.0 (the `fingerprint_signal` allowlist and
`analytics::IdentityHasher` the normalizer/writer must match)
**Blocks:** 02, 03

## Objective

Implement the `IFingerprintProvider` abstraction, its `FingerprintNormalizer`
boundary, the three provider implementations (`FingerprintProProvider`,
`ThumbmarkProvider`, `NoopFingerprintProvider`), and the injected
`IFingerprintProClient` verification seam with a fixture-backed fake.
`FingerprintJsOssProvider` is **dropped** (ThumbmarkProvider is the single
fallback — ADR 0004 §10). Configuration is `ServerConfig`/CLI/env: the
`fingerprinting:` YAML block and `mode: fast_redirect|enhanced_analytics|
disabled` are **dropped** entirely (ADR 0004 §10, "Superseded spec promises").

## Files to add

Public headers (`include/url_shortener/fingerprint/`):

```text
include/url_shortener/fingerprint/fingerprint_envelope.hpp
include/url_shortener/fingerprint/i_fingerprint_provider.hpp
include/url_shortener/fingerprint/fingerprint_normalizer.hpp
include/url_shortener/fingerprint/i_fingerprint_pro_client.hpp
include/url_shortener/fingerprint/providers/fingerprint_pro_provider.hpp
include/url_shortener/fingerprint/providers/thumbmark_provider.hpp
include/url_shortener/fingerprint/providers/noop_fingerprint_provider.hpp
```

Implementations (each `.cpp` listed in a new `FINGERPRINT_SOURCES` list in
`sources.cmake`, compiled into `url_shortener_common`):

```text
src/fingerprint/fingerprint_envelope.cpp
src/fingerprint/fingerprint_normalizer.cpp
src/fingerprint/providers/fingerprint_pro_provider.cpp
src/fingerprint/providers/thumbmark_provider.cpp
src/fingerprint/providers/noop_fingerprint_provider.cpp
```

## Files to modify

```text
include/url_shortener/core/config.hpp    # add ServerConfig::fingerprint block
src/cli_parser.cpp                        # parse the flags/env below
```

## Config (ServerConfig/CLI/env; ADR 0004 §10 — no app YAML)

| Flag | Env | Default | Meaning |
|---|---|---|---|
| `--fingerprint-tracking-enabled` | - | `false` | Enables the public tracking endpoints (subtask 03). |
| `--fingerprint-provider` | - | `noop` | `noop`\|`thumbmark`\|`fingerprint_pro`. |
| - | `URL_SHORTENER_FINGERPRINT_PRO_API_KEY` | unset | Fingerprint Pro API key. **Secret**; never logged, never in `system.info`, never in an error body. |
| `--fingerprint-risk-medium` / `-high` / `-critical` | - | `25` / `50` / `75` | Risk-level thresholds (consumed by subtask 02). |
| `--fingerprint-tracking-rate-limit` / `-window-seconds` | - | `60` / `60` | Per-peer ingest throttle: max accepted POSTs per window, window length in seconds (subtask 03). |
| `--fingerprint-tracking-max-body-bytes` | - | `16384` | Tracking-route request body cap in bytes; the Beast parser `body_limit` for `POST /api/v1/tracking/*` is set to this so oversize is refused while streaming (subtask 03, G6). Must be `> 0` and `<= max_request_body_bytes` (65536). |
| `--fingerprint-tracking-queue-capacity` | - | `512` | `tracking::BoundedTrackingQueue` capacity in items; excess is dropped-on-overflow (subtask 06, G6). |
| `--fingerprint-tracking-batch-size` | - | `32` | Worker drain batch size; each drained batch is one bounded write transaction on `admin_auth.db` (subtask 06, D5). Must be `> 0` and `<= queue capacity`. |
| `--fingerprint-tracking-flush-interval-ms` | - | `500` | Worker drain cadence in ms; bounds the tracking write rate to `<= batch-size` rows per interval (`<= 64 rows/s` at defaults) so tracking never out-competes admin writes (subtask 06, D5/G7). |
| `--fingerprint-tracking-busy-timeout-ms` | - | `250` | `PRAGMA busy_timeout` on the worker's own SQLite connection, deliberately short so the worker yields the single-writer lock quickly to admin login/session/audit writes and drops under contention (subtask 06, D5/G7). |

These pins are parsed onto `ServerConfig::fingerprint` here and consumed in
subtasks 03 (body limit, throttle) and 06 (queue, batch, flush interval,
busy_timeout). The canonical pinned-numbers table lives in subtask 06.

`ServerConfig::fingerprint` is a nested struct holding the provider selector,
the three risk thresholds, the tracking-enabled flag, and the rate-limit
settings. **Gating (applied in subtask 06 at wiring time, not here):**
`--fingerprint-tracking-enabled` has effect only with `--admin-enabled` (the
identity store lives in the admin data dir); without `--admin-enabled` tracking is
**forced off with a clear startup message** (the public server still starts). The
non-default `URL_SHORTENER_ANALYTICS_HASH_SALT` is already required fatally by
admin mode, so a tracking writer always has a usable
`analytics::IdentityHasher`; no message logs the salt. This subtask only parses
the flags and records them on `ServerConfig::fingerprint`.
The API key is read from env at startup and held in memory only;
it must never be copied into a log line, a `CommandRequest`/`CommandResult`,
or `system.info` (`observability::redactSecretValue` applies to any key named
`*token*`/`*secret*`/`*password*`; treat the API key with the same rule).

## Types and interfaces (described, not implemented)

- `ClientFingerprintEnvelope` / `FingerprintSignals` (`fingerprint_envelope.hpp`):
  the single normalized shape. Envelope fields: `provider`,
  `provider_request_id`, **`visitor_id_value`** (the provider's raw visitor
  identifier string, hashed server-side by the worker — never a client-supplied
  hash), **`fingerprint_value`** (the provider's raw fingerprint identifier
  string, hashed server-side), `confidence`, `collected_at`,
  `collection_duration_ms`, `signals`. **G1 / T-206 (binding rename).** The
  wire/envelope fields that previously read `visitor_id_hash` / `fingerprint_hash`
  are renamed to `visitor_id_value` / `fingerprint_value` **everywhere** (this
  file, subtask 03's `TrackingIngestItem` carry, subtask 06 step 3) to make it
  structurally impossible to store a client-asserted join key. The client sends
  **raw** provider identifier values only; the worker computes every stored
  `*_hash` via `analytics::IdentityHasher::hash(Kind, value)` over the server
  salt (subtask 06). **Any inbound field whose name ends in `_hash` is ignored**
  by the normalizer — never parsed into the envelope, never stored, never used as
  a key. The envelope carries no `*_hash` field at all. `FingerprintSignals`: bot,
  incognito,
  vpn, proxy, tor, relay, datacenter, tampering + `tampering_confidence`,
  `anomaly_score`, `anti_detect_browser`, `virtual_machine`, `developer_tools`,
  velocity signals. **No** raw component fields and **no**
  `raw_debug_payload_ref` (raw payload storage is dropped with the YAML block).
  **Allowlist alignment (as-built, task 05.0).** When the ingest service later
  persists signals (subtask 06), each `{name, value}` must match the fixed
  `fingerprint_signal.signal_name` allowlist — the 18 names in
  [ADR 0004 §12](/docs/adr/0004-admin-console-reconciliation.md): `browser_family`,
  `browser_major_version`, `os_family`, `device_class`, `confidence`, `bot`,
  `incognito`, `vpn`, `proxy`, `tor`, `relay`, `datacenter`, `tampering`,
  `tampering_confidence`, `anomaly_score`, `anti_detect_browser`,
  `virtual_machine`, `developer_tools`. `FingerprintNormalizer` is the one place
  that projects provider output onto these names and length-bounds +
  control-strips each value; a signal outside the allowlist is **dropped**, never
  stored. The `FingerprintSignals` struct fields are the in-process carrier;
  mapping them to the allowlisted `{name, value}` rows is a normalizer
  responsibility (do not invent new persisted names).
- `analytics::IdentityHasher` (`include/url_shortener/analytics/identity_hasher.hpp`,
  as built by task 05.0) is the **only** place identity values are hashed; this
  subtask does **not** add a hashing type. The envelope carries the provider's
  raw `visitor_id_value` / `fingerprint_value`; coarsening
  (`IdentityHasher::coarsenIp`) and hashing (`IdentityHasher::hash(Kind, value)`)
  happen in the write pipeline (subtask 06), never in the normalizer or a
  provider. The normalizer never emits, and no type in this subtask holds, a
  precomputed `*_hash`.
- `IFingerprintProvider` (`i_fingerprint_provider.hpp`): abstract; a concrete
  provider turns an inbound client payload (+ optional Pro verification) into
  a provider-specific result. `FingerprintProProvider`/`ThumbmarkProvider`/
  `NoopFingerprintProvider` implement it. Selection is config-driven
  (`fingerprint.provider`) with no call-site change.
- `FingerprintNormalizer` (`fingerprint_normalizer.hpp`): the **one** place
  provider-specific JSON is parsed (using only `core/utils.hpp` /
  `commands/json_scan.hpp` — no JSON library), producing a
  `ClientFingerprintEnvelope`. Provider-specific shapes never escape it
  (contract C1).
- `IFingerprintProClient` (`i_fingerprint_pro_client.hpp`): the minimal
  outbound-verification seam — a single method taking a request-id/token and
  returning a normalized verification result or an error (`bool` + `*error`).
  The shipped implementation is a **fixture-backed fake**,
  `FixtureFingerprintProClient`, reading `tests/fixtures/fingerprints/`
  (test-only; not compiled into `url_shortener_common`). A real
  `HttpFingerprintProClient` is a future seam, **off by default** (there is no
  outbound HTTP client in the codebase yet).

## Requirements

1. `IFingerprintProvider` is abstract; each provider returns a raw,
   provider-specific result consumed only by `FingerprintNormalizer`.
2. `FingerprintProProvider` surfaces at least: `visitor_id`, `request_id`,
   `confidence`, bot, incognito/private, VPN/proxy/relay/datacenter, tampering
   + confidence + ML/anomaly score, anti-detect-browser, virtual-machine,
   developer-tools/automation, velocity — all via the normalizer, verified
   through the injected `IFingerprintProClient`.
3. `ThumbmarkProvider` documents its limitations in code comments
   (browser-only, spoofable, unverifiable server-side) and emits a lower
   `confidence` than the production provider. **D1 / T-204 (binding):** identity
   from the `thumbmark` and `noop` providers is **unverified client identity** and
   the envelope `confidence` must reflect that — `thumbmark`/`noop` emit a
   strictly lower `confidence` than a server-verified `fingerprint_pro` result, so
   the analyzer (subtask 02) can cap their influence. Poisoning of the
   open-source-fallback (`thumbmark`/`noop`) identity graph is an **accepted,
   recorded residual** for this no-Pro run; a live, server-verified provider is
   the only thing that raises trust and is out of scope (T-216).
4. `NoopFingerprintProvider` yields a minimal/empty envelope for tests and the
   default `noop` mode.
5. Provider selection is config-driven; switching `fingerprint.provider`
   changes the provider with no business-logic change.

## Constraints

- Provider raw JSON must never escape `FingerprintNormalizer`; no other file
  parses a provider-specific payload shape (contract C1).
- The API key is a secret: never logged, never in `system.info`, never
  reflected in an error (ADR 0004 §10; CLAUDE.md secrets rule).
- The `FingerprintNormalizer` is the only code that parses provider JSON; it
  projects onto the fixed 18-name `signal_name` allowlist, clamps every numeric
  signal to its domain (`confidence` / `anomaly_score` / `tampering_confidence`
  ∈ `[0,1]`; booleans strictly `0`/`1`), `StripControl`+length-caps each
  `signal_value_bounded` to **128 bytes**, caps at **64** persisted signals per
  payload, and **drops** anything off-allowlist (never persisted). It bounds JSON
  **nesting depth to 32** and **total token count to 1024** (G6); a payload that
  exceeds either bound is dropped, not partially parsed. These three are fixed
  normalizer constants, not flags.
- C++17 only; Doxygen completeness and `.clang-tidy`/`.clang-format`
  conventions per CLAUDE.md.

## Security requirements

Standing requirements from the Task 06.0 threat model that bind this subtask
(`docs/security/0002-06.0-fingerprint-tracking-threat-model.md`):

- **[1 / T-206]** The envelope carries raw `visitor_id_value` / `fingerprint_value`
  only; no `*_hash` field exists on it, and any inbound `*_hash` field is ignored.
- **[3 / T-205 / §12]** The normalizer is the sole provider-JSON parser (C1);
  18-name allowlist, numeric clamp, control-strip + length cap, off-allowlist drop,
  nesting/token bounds.
- **[4 / T-204 / D1]** `thumbmark`/`noop` identity is low-confidence; the envelope
  `confidence` reflects it so subtask 02 can cap its influence.
- **[15 / T-216]** No outbound HTTP client is constructed; the Pro path uses the
  injected `FixtureFingerprintProClient` only; the API key is a secret under
  `redactSecretValue` (never logged / in `system.info` / in an error).

## Success criteria

- [ ] `IFingerprintProvider` exists with `FingerprintProProvider`,
      `ThumbmarkProvider`, and `NoopFingerprintProvider` implementations (no
      FingerprintJS OSS).
- [ ] Switching `--fingerprint-provider` selects a different provider without
      touching call sites.
- [ ] `FingerprintNormalizer` produces a valid `ClientFingerprintEnvelope`
      from each provider's raw fixture output.
- [ ] `ServerConfig::fingerprint` parses every flag/env with the documented
      defaults; the API key never appears in any log or `system.info` output.
- [ ] `FixtureFingerprintProClient` drives Pro verification from
      `tests/fixtures/fingerprints/` with no network access.
