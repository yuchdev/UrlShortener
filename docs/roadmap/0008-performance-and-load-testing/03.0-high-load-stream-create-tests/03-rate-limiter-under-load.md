# 03 - Rate-limiter behaviour under load

**Parent task:** 03.0 High-load / stream-of-URL-creation tests
**State:** ⬜ Not started
**Depends on:** 01 (load driver)
**Blocks:** none

## Objective

When a rate limiter is configured, prove under load that `429` engages at the
configured threshold and **never below it**: requests under the limit always
succeed, requests over the limit are rejected with `429`, and the limiter fails
open on backend error. New benchmark handed to `cpp-expert`.

## Files to add

```text
tests/load/ratelimit/rate_limiter_under_load.cpp
```

## Requirements

1. Configure an `IRateLimiter` with a known `{limit, window}` and drive, via the
   Task 03.0/01 `LoadDriver`, two regimes:
   - **below threshold** - offered rate kept under the configured limit: expect
     **zero** `429`s (the limiter must never reject a legitimate request below
     the threshold);
   - **above threshold** - offered rate pushed over the limit: expect `429`s to
     engage, and report the fraction rejected vs the theoretical excess.
2. Report, per regime: request throughput, allowed vs rejected counts, the `429`
   rate, and latency of the allowed path (the limiter check must be cheap).
3. Assert advisorily: below-threshold `429` count is exactly zero; above-
   threshold rejection engages and tracks the configured limit within a tolerance
   (`RateLimitDecision` semantics). A breach is reported advisorily unless
   explicitly gated (SC8).
4. **Fail-open** check: with the limiter backend forced into error, requests are
   **allowed** (never blocked) - a limiter backend failure must not deny
   legitimate traffic, matching the project's fail-open rate-limit contract.
   Which path the limiter is wired into (redirect today; a public-create limiter
   is 0004 SC5 work) is noted; this benchmark measures whichever `IRateLimiter`
   wiring exists in the tree, and skips with a clear message if none is
   configurable in-process.
5. Records: allowed/rejected counts, rate_429 (fraction), allowed-path p50/p95/
   p99, through the `PerfRecorder`, with units. SC5 methodology;
   `skip_if_not_release()`; `UNRELIABLE` suppression.

## Constraints

- In-process; new `load` label; `RUN_SERIAL`; larger `TIMEOUT`.
- Release-only; advisory (SC8).
- Fail-open is correct behaviour: a backend error allowing traffic is the pass
  condition, not a failure.
- Use `ManualClock` to make the rate window deterministic.
- No secrets/PII (SC7).
- `cpp-expert` implements; `testing-expert` reviews the threshold-engagement and
  fail-open assertions; `app-architect` specifies.

## Success criteria

- [ ] `load__rate_limiter_under_load` drives below- and above-threshold regimes
      and reports allowed/rejected counts, `429` rate, and allowed-path latency.
- [ ] Below threshold yields zero `429`s; above threshold engages `429`s tracking
      the configured limit within tolerance.
- [ ] A forced limiter-backend error results in requests being allowed
      (fail-open), not blocked.
- [ ] Records through the recorder with units; Debug skips; unreliable runs
      marked; absent limiter wiring skips with a clear message.
