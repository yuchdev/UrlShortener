# Task 02.0 - Low-latency benchmark coverage

**Parent milestone:** [Milestone 0008 - Performance and Load Testing](/docs/roadmap/0008-performance-and-load-testing/plan.md)
**Status:** ⬜ Not started

## Scope

Extend real benchmark coverage beyond the redirect fast path. Today only
`redirect__redirect_fast_path_guard` has real numbers; this task adds real
latency benchmarks for the four uncovered performance-critical paths, all
driving the **real** `Router`/`CommandRegistry`/storage adapters in-process (the
redirect guard's proven pattern) and all writing through the Task 01.0
`PerfRecorder`:

- **link creation** (`POST /api/v1/links` / `link.create`);
- the **command-dispatch envelope** (validate → authorize → `ArgSpec` → handler)
  measured independently of HTTP;
- **cache-aside hit/miss** behaviour per storage backend;
- the three **analytics placeholders** turned into real measurements - the TODO
  this milestone inherits from 0006.

All benchmarks follow the SC5 methodology (warm-up, ≥3 runs, median+variance,
identical dataset) and are Release-only (SC2), advisory, `perf`-labelled (SC3).

## Subtasks

| # | Document | Status | Depends on | Blocks |
|---|----------|--------|------------|--------|
| 01 | [Link-create latency benchmark](01-link-create-latency-benchmark.md) | ⬜ Not started | 01.0/04 | none |
| 02 | [Command-dispatch overhead benchmark](02-command-dispatch-overhead-benchmark.md) | ⬜ Not started | 01.0/04 | none |
| 03 | [Cache-aside hit/miss benchmark](03-cache-aside-hit-miss-benchmark.md) | ⬜ Not started | 01.0/04 | none |
| 04 | [Analytics placeholders to real measurements](04-analytics-placeholders-to-real.md) | ⬜ Not started | 01.0/04 | none |

## Key constraints

- In-process, standalone `main()` benchmarks driving the real router/registry/
  adapters - no socket, no spawned server - exactly like the redirect guard.
- Release-only (SC2); `perf` label; `RUN_SERIAL TRUE`; `TIMEOUT 300` (SC3).
- Every benchmark records through the Task 01.0 `PerfRecorder`
  ([plan.md SC4](/docs/roadmap/0008-performance-and-load-testing/plan.md)).
- Methodology per `docs/benchmarking.md` (SC5): warm-up, ≥3 runs, median +
  variance, identical dataset across runs.
- Use `ManualClock` where a benchmark needs deterministic time (expiry, TTL).
- No secrets/PII (SC7); synthetic targets only.
- Each new `.cpp` must be listed in `PERF_SOURCES` (SC6) - the CMake change is
  specified in Task 04.0 subtask 02 and performed by `cpp-expert`.
- `cpp-expert` implements; `testing-expert` authors/reviews coverage and
  reliability thresholds; `app-architect` specifies only (SC10).
