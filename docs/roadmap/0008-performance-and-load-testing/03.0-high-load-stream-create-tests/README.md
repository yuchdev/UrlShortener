# Task 03.0 - High-load / stream-of-URL-creation tests

**Parent milestone:** [Milestone 0008 - Performance and Load Testing](/docs/roadmap/0008-performance-and-load-testing/plan.md)
**Status:** ⬜ Not started

## Scope

A test category the project has never had: how the service behaves under a
**stream of URL creation** and sustained analytics load. The CI-facing tests
drive the real `Router`/`CommandRegistry` in-process with concurrent threads
(deterministic, portable); a documented `wrk`/`hey` script covers socket-level
load manually. These are **capacity engineering of the project's own service in
its own test environment** (loopback), consistent with `docs/benchmarking.md` -
never an attack on a third party.

This task introduces the new **`load`** CTest label (SC3) and must observe and
report:

- a **latency-degradation curve** as concurrency/duration increases;
- **error rate** under load;
- `BoundedClickEventQueue` **drop-on-overflow** behaviour under sustained
  analytics load;
- correct `429` **rate-limiter engagement** at the configured threshold, and
  never below it (when a limiter is configured).

All load tests record through the Task 01.0 `PerfRecorder`, are Release-only
(SC2), advisory (SC8), and follow the SC5 methodology.

## Subtasks

| # | Document | Status | Depends on | Blocks |
|---|----------|--------|------------|--------|
| 01 | [In-process sustained + bursty create load](01-in-process-sustained-bursty-create-load.md) | ⬜ Not started | 01.0/04 | 02, 03 |
| 02 | [Queue-overflow under load](02-queue-overflow-under-load.md) | ⬜ Not started | 01 | none |
| 03 | [Rate-limiter under load](03-rate-limiter-under-load.md) | ⬜ Not started | 01 | none |
| 04 | [External `wrk`/`hey` create-stream script](04-external-wrk-hey-create-stream-script.md) | ⬜ Not started | none | none |

## Key constraints

- CI-facing load is **in-process** against the real router/registry (SC9); no
  spawned server, no socket, deterministic on any runner.
- New **`load`** CTest label, excluded from the default union **and** from `perf`
  (SC3); `RUN_SERIAL TRUE` and a **larger** `TIMEOUT` than `perf` (e.g. `600`),
  justified per subtask. The `LOAD_SOURCES` list + registration is specified in
  Task 04.0 subtask 02 and performed by `cpp-expert`.
- Release-only (SC2); advisory by default (SC8); records through the Task 01.0
  recorder.
- Methodology per `docs/benchmarking.md` (SC5): warm-up, ≥3 runs, median +
  variance, identical dataset/config across runs.
- The `wrk`/`hey` script targets `127.0.0.1` only and is **not** a CTest target
  (SC9).
- No secrets/PII (SC7); synthetic targets only.
- `cpp-expert` implements; `testing-expert` authors/reviews load coverage and
  thresholds; `app-architect` specifies only (SC10).
