# 05 - Tests and Fixtures

> Amended 2026-12-02 per ADR 0004 (amend); amended 2026-12-04 for the subtask-06
> write pipeline, the reserved admin-tree stems, and the as-built explorer-read
> field assertions.

**Parent task:** 06.0 Fingerprint Provider and Suspicion Analyzer
**State:** ✅ Complete
**Depends on:** 03, 04, 06
**Blocks:** none

## Objective

Cover the normalizer, suspicion analyzer, risk scorer, the
`ServerConfig::fingerprint` flag parsing, the public tracking endpoints, the
off-`io_context` write pipeline (subtask 06), and the `web/tracker/` bundle,
backed by synthetic fingerprint fixtures and the fixture-backed
`IFingerprintProClient` fake.

## Test placement and reserved stems (as-built)

Two homes, matching where the code lives:

- **New fingerprint module** (`src/fingerprint/`): pure unit tests under
  `tests/unit/fingerprint/` → `fingerprint__<stem>` (ADR 0004 §13). No collision
  with the admin tree (different prefix); normalizer/analyzer/risk/config +
  provider tests live here.
- **Tracking handlers** (`src/tracking/`, public listener): integration tests
  under `tests/integration/tracking/` → `tracking__<stem>` (ADR 0004 §13).
- **Write path into the admin identity store** (subtask 06): because these extend
  task 05.0's identity tests (which live in the admin tree — `admin__31`-`38`
  unit, `admin__23`/`25` integration, `admin__03` contract), they use the
  **reserved admin stems**: `tests/unit/admin` **39-49** (and **50-69** held in
  reserve), `tests/integration/admin` **after 25**, `tests/contract/admin`
  **after 03**, and e2e shell **section 36+**. Subtask 06 enumerates its specific
  stems (`admin__39`-`42` unit, `admin__26` integration, `admin__04` contract,
  e2e section 36); this subtask owns the fingerprint/tracking-prefixed tests
  below and the fixtures.

## Files to add

Test support (test-only; not in `url_shortener_common`):

```text
tests/unit/fingerprint/support/fixture_fingerprint_pro_client.hpp
tests/unit/fingerprint/support/fixture_fingerprint_pro_client.cpp
```

Backend unit (`tests/unit/fingerprint/` → `fingerprint__<stem>`, label `unit`;
add to `FINGERPRINT_UNIT_SOURCES`):

```text
tests/unit/fingerprint/01_fingerprint_normalizer_test.cpp
tests/unit/fingerprint/02_suspicion_analyzer_test.cpp
tests/unit/fingerprint/03_risk_score_test.cpp
tests/unit/fingerprint/04_fingerprint_config_flags_test.cpp
```

Backend integration (`tests/integration/tracking/` → `tracking__<stem>`, label
`integration`; add to `TRACKING_INTEGRATION_SOURCES`):

```text
tests/integration/tracking/01_tracking_api_test.cpp
tests/integration/tracking/02_tracking_rate_limit_test.cpp
tests/integration/tracking/03_redirect_tracking_isolation_test.cpp
tests/integration/tracking/04_tracking_gpc_dnt_drop_test.cpp
tests/integration/tracking/05_tracking_response_indistinguishable_test.cpp
```

Fixtures:

```text
tests/fixtures/fingerprints/normal_chrome.json
tests/fixtures/fingerprints/bad_bot_selenium.json
tests/fixtures/fingerprints/anti_detect_browser.json
tests/fixtures/fingerprints/high_anomaly_score.json
tests/fixtures/fingerprints/many_ips_same_visitor.json
tests/fixtures/fingerprints/many_fingerprints_same_ip.json
tests/fixtures/fingerprints/pro_verification_ok.json
tests/fixtures/fingerprints/pro_verification_error.json
```

Public tracker (`web/tracker/`, its own test runner):

```text
web/tracker/src/fingerprint_client.test.ts
web/tracker/src/send_beacon.test.ts
```

## Requirements

1. Fixtures are synthetic (CreepJS-style inconsistent/headless/stealth
   patterns as inspiration only; no CreepJS runtime dependency anywhere).
2. `01_fingerprint_normalizer_test` covers each provider's raw shape
   normalizing into `ClientFingerprintEnvelope`, including the
   `FixtureFingerprintProClient` verification path.
3. `02_suspicion_analyzer_test` runs every fixture and asserts the expected
   `risk_reasons[]` fire (e.g. `bad_bot_selenium.json` → `bad_bot_detected`;
   `many_ips_same_visitor.json` → `many_ips_for_same_fingerprint`).
4. `03_risk_score_test` covers score→level boundary mapping and
   config-threshold overrides (change `--fingerprint-risk-*`, observe a
   different level for the same score).
5. `04_fingerprint_config_flags_test` covers `ServerConfig::fingerprint` flag/
   env parsing and defaults (there is no YAML `FingerprintConfig`), and asserts
   the API key is never echoed into `system.info` or any log.
6. `01_tracking_api_test` (`tracking__`) covers the **handler** contract of
   `POST /api/v1/tracking/fingerprint`: a valid payload validates and is accepted
   (enqueued), and the validation-failure paths (oversized/stale/malformed, no raw
   input reflected, disabled-tracking answers like an unmatched route). The full
   **end-to-end persist** assertion (public POST → identity rows → non-zero admin
   reads) is `admin__26` in subtask 06, over the real SQLite admin store.
   `02_tracking_rate_limit_test` covers per-peer throttling.
7. `03_redirect_tracking_isolation_test` is a `commands__80`-style test proving
   the redirect fast path and the public listener carry **no** tracking/admin
   coupling and the redirect response is unchanged when tracking is enabled or
   disabled.
8. Public-tracker tests cover ThumbmarkJS collection and the
   `sendBeacon`→`fetch(keepalive)` fallback (no interstitial/timeout-redirect
   test — that path is dropped), **plus** (D2 / T-214): with
   `navigator.globalPrivacyControl` or `navigator.doNotTrack` set the tracker
   collects nothing and sends no beacon, and a storage audit shows no persisted
   identifier.
9. **D1 / T-204 (`02_suspicion_analyzer_test` extends):** a fixture posting a
   forged `visitor_id`/`fingerprint` for an existing subject cannot by itself drive
   that subject to `critical`; a `thumbmark`/`noop` envelope carries low
   `confidence`; a `critical` outcome requires a server-observed corroborating
   signal.
10. **T-216 (`04_fingerprint_config_flags_test` or a sibling `fingerprint__`
    test):** with `--fingerprint-provider=fingerprint_pro` no outbound socket / HTTP
    client is constructed; the Pro path uses the injected `FixtureFingerprintProClient`
    only.
11. **D4 / T-210 (`02_tracking_rate_limit_test` asserts):** the throttle key is the
    TCP peer; no request header (`X-Forwarded-For`, etc.) changes the key or the
    coarse IP that the worker later derives.
12. **D2 / T-214 (`04_tracking_gpc_dnt_drop_test`, `tracking__`):** a POST with
    `Sec-GPC: 1` or `DNT: 1` gets the normal `202`/`204` and is dropped before
    enqueue (no identity row results, verified via the admin read surface).
13. **No-oracle (`05_tracking_response_indistinguishable_test`, `tracking__`):** the
    response for an existing, missing, and disabled slug, and for accepted vs.
    dropped-overflow events, is byte-identical; disabled tracking answers exactly
    like an unmatched route.
14. **G1 / T-206:** covered by `admin__43` (subtask 06) — a payload carrying
    `fingerprint_hash`/`visitor_id_hash`/`ip_hash` has those fields ignored and the
    stored hash equals `HMAC(subkey, raw value)`.

## Constraints

- `normal_chrome.json` must exist and produce a `low` risk level with an
  empty/minimal `risk_reasons[]` — proving the analyzer does not over-trigger
  on legitimate traffic.
- **Fixture realism (T-182).** Every fixture uses documentation ranges only — RFC
  5737 IPv4 (`192.0.2.0/24`, `198.51.100.0/24`, `203.0.113.0/24`), RFC 3849 IPv6
  (`2001:db8::/32`), `example.com` hosts, and clearly-fake visitor/fingerprint
  ids; no real IP/UA/provider id. A fixture lint asserts IP/host values fall in
  those ranges.
- **Explorer-read fields (as-built).** The `admin__04` contract test asserts every
  persisted `tracking_event` row carries the fields the explorer's related-lists
  read: `slug`, `occurred_at`, `risk_level`, an origin-only `referrer_bounded`,
  and the `visitor_profile_id` / `fingerprint_id` / `ip_id` surrogate links — so
  `visitor.related{events}`, `fingerprint.related{events}`, and `ip.related{events}`
  render a complete row with no `_hash` and no raw IP.
- Add transport-agnostic normalizer/analyzer cases to the conformance corpus
  where applicable (ADR 0004 §13) — though the tracking **handlers** are not
  commands and are covered by integration tests, not the command conformance
  corpus.

## Verification commands

```bash
ctest --test-dir cmake-build -R "^(fingerprint|tracking)__" --output-on-failure
cd web/tracker && npm run test
```

## Success criteria

- [ ] All fixtures produce their documented expected risk reason(s)/level;
      `normal_chrome.json` is `low`.
- [ ] All `fingerprint__` and `tracking__` backend tests pass under CTest.
- [ ] `03_redirect_tracking_isolation_test` and
      `commands__80_redirect_isolation_test` stay green.
- [ ] Public-tracker tests pass; the API key never appears in any output.
