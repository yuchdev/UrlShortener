# Milestone 0008 - Performance and Load Testing - Status

Tracks progress against [plan.md](/docs/roadmap/0008-performance-and-load-testing/plan.md).

## Current status

| Task | Name | Status | Tests |
|------|------|--------|-------|
| 01.0 | Results-history / trace store | ⬜ Not started | 0 |
| 02.0 | Low-latency benchmark coverage | ⬜ Not started | 0 |
| 03.0 | High-load / stream-of-URL-creation tests | ⬜ Not started | 0 |
| 04.0 | Trend reporting and CI wiring | ⬜ Not started | 0 |
| 05.0 | Tests, docs, and rollout | ⬜ Not started | 0 |

**Legend:** ✅ Complete · 🔶 In progress / partial · ⬜ Not started

**Current gate status:** 0% implemented. This milestone is design-complete
(5 tasks decomposed into 19 subtasks) but has no code yet. It is effectively
**independent** of other milestones: it only reads code already present in the
tree - the redirect fast path and analytics pipeline on `master`, and the
unified command model from the completed Milestone 0006 (the redirect guard
`tests/perf/redirect/redirect_fast_path_guard.cpp` already constructs a full
`CommandRegistry` + documented services + an idle `JobRunner` in-process, so the
command-layer headers this milestone benchmarks already compile here). It adds no
product behaviour, no new command, and no new storage port, so it can be
scheduled at any time.

Verified against the codebase as of 2026-12-12:
- `tests/perf/redirect/redirect_fast_path_guard.cpp` exists and is the one real
  benchmark (Release-only, calibration-normalised, advisory, compares against
  `tests/perf/redirect/baseline.json`).
- `tests/perf/analytics/queue_overflow_redirect_tail_latency.cpp`,
  `redirect_analytics_enabled_vs_disabled.cpp`, and
  `worker_batch_insert_throughput.cpp` are still one-line-print placeholders.
- `PERF_SOURCES` in `sources.cmake` lists exactly those four files; there is no
  `LOAD_SOURCES` list and no `load` CTest label yet.
- `.github/workflows/perf-analytics.yml` runs `ctest -L perf || true` nightly,
  `continue-on-error: true`, with `URLSHORTENER_PERF_GATE` unset (advisory).
- `docs/testing/README.md` §3.5 documents only the `perf` label.

## Notes & decisions

- **This milestone owns the analytics perf placeholders.**
  `tests/perf/README.md` and
  [0006 subtask 07.0/30](/docs/roadmap/0006-unified-command-model-and-tui/07.0-tests-and-conformance/30-perf-label-registration.md)
  both defer "making the analytics perf tests meaningful" to "the analytics
  milestone". That is this milestone. Turning the three placeholders into real
  measurements is an in-scope deliverable (Task 02.0 subtask 04), not optional.
  See [00-decision-record.md](/docs/roadmap/0008-performance-and-load-testing/00-decision-record.md) §4.
- **JSON-lines is the canonical history sink; SQLite is optional.** Append-only
  JSON-lines is diffable, needs no schema migration, and publishes trivially as a
  CI artifact; the optional internal SQLite sink is for richer local querying
  only. Both are **outside the command model** and never touch the `db.*`
  allowlist (`links`, `click_events`, `jobs`). See
  [00-decision-record.md](/docs/roadmap/0008-performance-and-load-testing/00-decision-record.md) §1
  and [plan.md SC1](/docs/roadmap/0008-performance-and-load-testing/plan.md).
- **A new `load` label, not an overloaded `perf`.** Latency guards and sustained
  high-load streams have different runtimes, timeouts, and failure semantics;
  keeping them in separate labels lets `-L perf` stay short and lets the load
  suite carry a larger `TIMEOUT`. Both stay out of the default developer union.
  See [00-decision-record.md](/docs/roadmap/0008-performance-and-load-testing/00-decision-record.md) §2.
- **In-process load for CI; `wrk`/`hey` for manual socket-level runs.** The
  CI-facing load tests drive the real `Router`/`CommandRegistry` in-process for
  determinism; the socket-level scripts run manually against `127.0.0.1`,
  framed as capacity engineering of the project's own service, consistent with
  `docs/benchmarking.md`. See
  [00-decision-record.md](/docs/roadmap/0008-performance-and-load-testing/00-decision-record.md) §3.
- **Exactly one declared `hardware_class` is ever gated.** Every record carries
  a stable, declared `hardware_class` tag (not an auto-detected guess); the
  trend tool and any baseline/gate comparison group strictly by `benchmark` +
  `build_type` + `hardware_class`, and only the CI runner's declared class ever
  carries a committed baseline or a hard gate - a MacBook Air, a MacBook Pro,
  and CI are never compared against each other. See
  [00-decision-record.md](/docs/roadmap/0008-performance-and-load-testing/00-decision-record.md) §5
  and [plan.md SC11](/docs/roadmap/0008-performance-and-load-testing/plan.md).
- **Advisory by default, always.** Every new check is advisory; gate promotion
  (`URLSHORTENER_PERF_GATE=1`) is an explicit, reviewed, per-check decision, and
  a threshold is never silently relaxed to make a run pass
  ([plan.md SC8](/docs/roadmap/0008-performance-and-load-testing/plan.md)).
- **No product code changes.** This milestone measures existing behaviour; it
  modifies nothing under `src/`/`include/`. All work is test/tooling/docs.

## Decomposition tree (as built)

```text
docs/roadmap/0008-performance-and-load-testing/
  plan.md
  status.md
  00-decision-record.md
  01.0-results-history-trace-store/                 (5 subtasks)
    README.md
    01-results-record-schema-and-metadata.md
    02-jsonlines-history-writer.md
    03-optional-internal-sqlite-sink.md
    04-shared-perf-recorder-helper.md
    05-migrate-redirect-baseline-to-recorder.md
  02.0-low-latency-benchmark-coverage/              (4 subtasks)
    README.md
    01-link-create-latency-benchmark.md
    02-command-dispatch-overhead-benchmark.md
    03-cache-aside-hit-miss-benchmark.md
    04-analytics-placeholders-to-real.md
  03.0-high-load-stream-create-tests/               (4 subtasks)
    README.md
    01-in-process-sustained-bursty-create-load.md
    02-queue-overflow-under-load.md
    03-rate-limiter-under-load.md
    04-external-wrk-hey-create-stream-script.md
  04.0-trend-reporting-and-ci-wiring/               (3 subtasks)
    README.md
    01-trend-regression-reporting-tool.md
    02-load-label-and-sources-cmake-wiring.md
    03-nightly-workflow-advisory-and-gate-path.md
  05.0-tests-docs-and-rollout/                      (3 subtasks)
    README.md
    01-update-testing-and-perf-readme.md
    02-update-benchmarking-methodology.md
    03-final-acceptance-pass.md
```

5 task folders, 19 subtask files total.

## Per-task detail

Nothing is implemented yet. Each task folder's `README.md` carries its own
`⬜ Not started` status and subtask table; see the individual subtask files for
concrete file lists, numbered requirements, and per-subtask success criteria.
This section will gain per-task narrative detail once a task moves past
`⬜ Not started`.
