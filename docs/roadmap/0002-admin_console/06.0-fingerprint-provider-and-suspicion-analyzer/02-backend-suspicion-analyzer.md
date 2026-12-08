# 02 - Backend Suspicion Analyzer

> Amended 2026-12-02 per ADR 0004 (amend); amended 2026-12-04 to source
> local-history inputs from the as-built identity counters/ports.

**Parent task:** 06.0 Fingerprint Provider and Suspicion Analyzer
**State:** ✅ Complete
**Depends on:** 01
**Blocks:** 03

## Objective

Implement the deterministic `SuspicionAnalyzer` rule engine and the
`RiskScore` calculator that turn a normalized fingerprint envelope plus
request/history context into `risk_score`, `risk_level`, and `risk_reasons[]`.
Thresholds and point values are read from `ServerConfig::fingerprint` (the
`--fingerprint-risk-medium/-high/-critical` flags from subtask 01), **not** a
YAML `FingerprintConfig` (dropped — ADR 0004 §10). The rule set and reason
vocabulary are otherwise unchanged from the original spec.

## Files to add

```text
include/url_shortener/fingerprint/suspicion_analyzer.hpp
include/url_shortener/fingerprint/risk_score.hpp
src/fingerprint/suspicion_analyzer.cpp
src/fingerprint/risk_score.cpp
```

Both `.cpp` are added to `FINGERPRINT_SOURCES` in `sources.cmake`.

## Inputs / outputs

`SuspicionAnalyzer::evaluate(const SuspicionContext&) -> SuspicionResult` is a
pure function of an explicit, caller-assembled `SuspicionContext` (snake_case
struct in `suspicion_analyzer.hpp`). It performs **no** repository or clock
access of its own — the write pipeline (subtask 06) reads the stores once and
fills the context, so the analyzer stays deterministic and unit-testable with no
backend.

`SuspicionContext` fields (described): the normalized `ClientFingerprintEnvelope`
+ `FingerprintSignals` (subtask 01); the request user-agent and origin-only
referrer; the coarse IP network string (`IdentityHasher::coarsenIp`, never a raw
IP); and the **local-history** figures the analyzer's consistency rules need,
drawn from the as-built identity stores by the caller:

- the owning visitor's stored counters before this event
  (`VisitorProfileRecord::known_fingerprint_count`, `known_ip_count`,
  `regeneration_attempt_count`, `redirect_count`),
- the coarse IP's `IpRecord::redirect_count` and the fingerprint's
  `FingerprintRecord::redirect_count`,
- bounded recent-window observations the writer computes for this slug/visitor/IP
  (redirect rate, failed-redirect burst, link spike) — each a small integer the
  caller derives; the analyzer never issues the query.

Output `SuspicionResult`: `risk_score` (0-100), `risk_level`
(`low|medium|high|critical`), `risk_reasons[]`. The score/level/reasons are then
written server-side onto the `current_risk_*` columns and the `tracking_event`
row by subtask 06; they are never settable by any command or request field
(T-180).

## Required risk reasons (at least)

```text
bad_bot_detected
anti_detect_browser_detected
browser_tampering_high_confidence
browser_tampering_medium_confidence
high_anomaly_score
virtual_machine_detected
vpn_proxy_tor_or_relay_detected
high_activity_device
many_fingerprints_from_same_ip
many_ips_for_same_fingerprint
fingerprint_regeneration_burst
redirect_rate_too_high
failed_redirect_burst
link_spike_detected
ua_client_hint_inconsistency
timezone_ip_geo_inconsistency
```

## Requirements

1. Rule categories: provider-signal rules, local-consistency rules,
   URL-specific rules.
2. Scoring draft (point values): bad bot +40, anti-detect browser +40,
   tampering high +35 / medium +20, anomaly_score>0.8 +35 / >0.5 +20,
   VPN/proxy/Tor/datacenter +10 to +25, same-IP-many-visitors /
   same-visitor-many-IPs +20 each, regeneration burst +30, rate-limit hit +20,
   failed-redirect burst +15. Risk levels derive from the configured
   thresholds: `< medium` → low, `[medium, high)` → medium, `[high, critical)`
   → high, `>= critical` → critical (defaults 25/50/75 ⇒ 0-24 low, 25-49
   medium, 50-74 high, 75-100 critical).
3. Thresholds are read from `ServerConfig::fingerprint`
   (`--fingerprint-risk-medium/-high/-critical`), not hardcoded, so they are
   tunable per environment. Point values live in `RiskScore` and are exercised
   at the boundary cases by tests.
4. `SuspicionAnalyzer` is a pure, deterministic function of its inputs — no
   hidden state, no randomness, no wall-clock dependence beyond passed-in
   `collected_at`/event timestamps — so identical inputs always produce
   identical output.
5. It runs for **every** fingerprint regardless of provider, including
   `NoopFingerprintProvider` and `ThumbmarkProvider` results (fewer signals,
   lower confidence).
6. **Unverified-identity cap (D1 / T-204 / T-205, binding).** When the envelope
   `provider` is `thumbmark` or `noop` (unverified client identity), **no single
   client-asserted signal alone may raise `risk_level` to `critical`**. A
   `critical` outcome on unverified identity requires at least one
   **server-observed corroborating signal** — a `SuspicionContext` figure the
   worker derived from the stored graph or the TCP peer, not from the client
   payload: `many_fingerprints_from_same_ip`, `many_ips_for_same_fingerprint`,
   `fingerprint_regeneration_burst`, `redirect_rate_too_high`, or
   `failed_redirect_burst`. The analyzer enforces this as a clamp: on unverified
   identity with no server-observed reason present, the computed level is capped at
   `high`. Client-asserted provider-signal rules (bad bot, anti-detect, anomaly,
   tampering, VM) may still contribute points and reasons but cannot by themselves
   cross the `critical` threshold. `normal_chrome.json` stays `low`.

## Constraints

- Keep rule evaluation and score summation separable: `SuspicionAnalyzer`
  decides which reasons apply; `RiskScore` sums point values and maps the
  total to a level using the configured thresholds — each independently
  testable.
- Risk, levels, reasons, and all `*_count` values are server-computed only; no
  command or request field may set them (T-180). The analyzer reads only its
  passed-in `SuspicionContext` and never a client-supplied risk/count value.

## Security requirements

Standing requirements from the Task 06.0 threat model that bind this subtask:

- **[4 / T-204 / D1]** No single client-asserted signal alone reaches `critical`
  without a server-observed corroborating signal; `normal_chrome.json` is `low`
  (requirement 6 above).
- **[5 / T-180]** Risk columns and counters are written only from analyzer output;
  no request/command/ArgSpec field sets `current_risk_*`, any `*_count`, or a
  signal value.
- **[3 / T-205]** The analyzer is a pure function of its **clamped** inputs (the
  normalizer bounds the signals in subtask 01); garbage/out-of-range values never
  reach the scorer unclamped.

## Success criteria

- [ ] `SuspicionAnalyzer` produces the correct `risk_reasons[]` for each rule
      category given a matching fixture.
- [ ] `RiskScore` maps totals to levels correctly at each configured boundary
      (default 24/25, 49/50, 74/75).
- [ ] Identical inputs produce identical output across repeated calls.
- [ ] Changing `--fingerprint-risk-*` changes the level for the same score
      (verified by a test).
