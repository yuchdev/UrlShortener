# 04 - Analytics placeholders to real measurements

**Parent task:** 02.0 Low-latency benchmark coverage
**State:** ⬜ Not started
**Depends on:** 01.0/04 (PerfRecorder)
**Blocks:** none

## Objective

Turn the three analytics perf **placeholders** into real measurements. This is
the specific TODO this milestone inherits from 0006
([00-decision-record.md](/docs/roadmap/0008-performance-and-load-testing/00-decision-record.md) §4);
closing it is the whole point of this subtask. Change handed to `cpp-expert`.

## Files to modify

```text
tests/perf/analytics/queue_overflow_redirect_tail_latency.cpp
tests/perf/analytics/redirect_analytics_enabled_vs_disabled.cpp
tests/perf/analytics/worker_batch_insert_throughput.cpp
```

All three are currently one-line `std::cout` placeholders. They are already
registered in `PERF_SOURCES` and under the `perf` label, so this subtask replaces
their bodies with real benchmark logic - it adds no new file and no new label.

## Requirements

1. **`redirect_analytics_enabled_vs_disabled`** - measure redirect dispatch
   latency with `ServerConfig::analytics_enabled` on vs off (the redirect guard
   already runs both passes for its own table; here the comparison *is* the
   result). Report the enabled-vs-disabled delta per
   `docs/benchmarking.md`'s "Required comparisons". The best-effort analytics
   hook must be shown not to materially change redirect latency.
2. **`queue_overflow_redirect_tail_latency`** - drive the redirect path hard
   enough that `BoundedClickEventQueue` reaches its bound and begins
   drop-on-overflow, and measure the **tail** (p95/p99) of redirect latency
   while overflow is occurring. The contract under test: queue overflow is
   silent and must not degrade redirect latency. Record the tail latencies and
   the observed drop count.
3. **`worker_batch_insert_throughput`** - measure `AnalyticsWorker` batch-insert
   throughput into an `IClickEventRepository` (ops/s), with the in-memory
   repository as the always-available backend and SQLite guarded/optional.
   Report throughput and per-batch latency.
4. All three follow SC5 (warm-up, ≥3 runs, median+variance, identical dataset),
   reuse calibration normalisation where latency is reported, record through the
   `PerfRecorder`, and `skip_if_not_release()`.
5. Advisory only; `UNRELIABLE` suppression on high self-spread.
6. The analytics pipeline is best-effort: these benchmarks observe it, they must
   never make redirect behaviour depend on analytics, and they must not log the
   analytics salt or any raw client identifier (SC7). Use the existing
   `ClientIdHasher`/`ClickEventSanitizer` path; feed synthetic events.

## Constraints

- In-process against the real analytics pipeline
  (`RedirectAnalyticsHook` → `BoundedClickEventQueue` → `AnalyticsWorker` →
  `IClickEventRepository`); standalone `main()`, no socket.
- Release-only; `perf` label (unchanged); `RUN_SERIAL`; `TIMEOUT 300`.
- `tests/perf/README.md`'s "Do not add real benchmark logic here" note is lifted
  by this subtask - Task 05.0 updates that note to say the analytics milestone
  has done so.
- No secrets/PII, no analytics salt, no raw client id (SC7).
- `cpp-expert` implements; `testing-expert` reviews that the overflow and
  enabled-vs-disabled contracts are genuinely exercised; `app-architect`
  specifies.

## Success criteria

- [ ] All three files are real measurements, not one-line prints, and still
      define their own `main()` under the `perf` label.
- [ ] enabled-vs-disabled reports the redirect-latency delta; overflow reports
      tail latency + drop count under sustained load; worker reports batch
      throughput (ops/s).
- [ ] Each records through the `PerfRecorder`; Debug skips; advisory on
      regression; unreliable runs marked.
- [ ] The inherited 0006 TODO is closed, and `tests/perf/README.md`'s placeholder
      caveat is updated accordingly in Task 05.0.
- [ ] No analytics salt, raw client id, or other secret/PII appears in output or
      records.
