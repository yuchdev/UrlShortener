# 01 - In-process sustained + bursty create load

**Parent task:** 03.0 High-load / stream-of-URL-creation tests
**State:** ⬜ Not started
**Depends on:** 01.0/04 (PerfRecorder)
**Blocks:** 02 (queue overflow), 03 (rate limiter)

## Objective

Build the in-process concurrent load driver and the first high-load benchmark: a
**stream of URL creation** - both sustained steady-state and bursty - driving the
real `Router`/`CommandRegistry` from multiple threads, reporting the
latency-degradation curve and error rate as concurrency and duration grow. New
harness + benchmark handed to `cpp-expert`.

## Files to add

```text
tests/load/support/load_driver.hpp          # reusable concurrency driver (threads, duration, burst profile)
tests/load/support/load_driver.cpp
tests/load/create/sustained_create_throughput.cpp
```

## Requirements

1. `LoadDriver` runs N worker threads issuing `link.create` requests through the
   real router for a fixed **duration** (not a fixed count), supporting two
   profiles: **sustained** (constant concurrency) and **bursty** (alternating
   high/low concurrency windows). It collects per-request latency and
   success/failure outcome without the collection itself becoming the bottleneck
   (per-thread buffers merged after the window).
2. The benchmark sweeps concurrency (e.g. 1, 4, 16, 64 workers) and reports, per
   level: throughput (creates/s), p50/p95/p99 latency, and error rate - i.e. a
   **degradation curve** showing how latency rises and throughput saturates as
   concurrency increases.
3. Records: one `PerfRecord` per concurrency level (stably named, e.g.
   `create_load_c16`) carrying throughput (ops/s), p50/p95/p99 (ns or ms), and
   error_rate (fraction) as `PerfMetric`s with units.
4. Follow SC5: warm-up window discarded, ≥3 measured windows per level, report
   median + variance, identical synthetic dataset/config across runs. Reuse
   calibration normalisation for the latency figures.
5. `skip_if_not_release()` for the Debug skip. Advisory only (SC8); an
   `UNRELIABLE` window (excessive spread) is marked and suppresses any gate check.
6. Deterministic and CI-safe: no socket, no spawned process; thread count and
   durations are modest enough to complete well within the `load` `TIMEOUT`
   (justify the chosen `TIMEOUT`, e.g. `600`, in the record/README).
7. Synthetic unique targets; the dataset reset/sizing between runs is documented
   so successive windows measure comparable work.

## Constraints

- In-process, real router, multi-threaded; standalone `main()`.
- Release-only; new `load` label; `RUN_SERIAL`; larger `TIMEOUT` than `perf`.
- No socket, no external host; this is loopback-equivalent in-process load (SC9).
- No secrets/PII; synthetic targets only (SC7).
- `cpp-expert` implements; `testing-expert` reviews the concurrency sweep and
  reliability handling; `app-architect` specifies.

## Success criteria

- [ ] `LoadDriver` runs a duration-bounded, N-thread create stream with sustained
      and bursty profiles and merges per-thread results without self-bottlenecking.
- [ ] `load__sustained_create_throughput` reports a degradation curve
      (throughput + p50/p95/p99 + error rate) across a concurrency sweep.
- [ ] One record per concurrency level is written through the `PerfRecorder`
      with units.
- [ ] Debug skips; advisory on regression; unreliable windows marked.
- [ ] Completes within the chosen `load` `TIMEOUT`; no socket or external host.
