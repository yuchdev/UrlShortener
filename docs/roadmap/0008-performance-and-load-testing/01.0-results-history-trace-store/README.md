# Task 01.0 - Results-history / trace store

**Parent milestone:** [Milestone 0008 - Performance and Load Testing](/docs/roadmap/0008-performance-and-load-testing/plan.md)
**Status:** ⬜ Not started

## Scope

Build the foundation every other task writes to: a durable, append-only
**results-history / trace store** and the shared `PerfRecorder` helper that turns
a benchmark's measured numbers into a record and appends it. This generalises
today's single committed snapshot (`tests/perf/redirect/baseline.json`) into a
trend line that a maintainer or CI job can diff over successive runs.

This task delivers:

- the record schema and run-metadata capture (timestamp, git commit/branch,
  build type, machine/CPU, calibration, benchmark name, metrics with units);
- a canonical **JSON-lines** history writer;
- an **optional** internal SQLite sink (a separate database file, never the
  production store, never on the `db.*` allowlist);
- the shared `PerfRecorder` support library linked by all perf/load benchmarks;
- a migration of the redirect guard so its existing baseline snapshot also emits
  a history record, proving the schema is a superset of `baseline.json`.

See [plan.md SC1](/docs/roadmap/0008-performance-and-load-testing/plan.md) (store
is outside the command model), [SC4](/docs/roadmap/0008-performance-and-load-testing/plan.md)
(record schema), and [SC2](/docs/roadmap/0008-performance-and-load-testing/plan.md)
(Release-only).

## Subtasks

| # | Document | Status | Depends on | Blocks |
|---|----------|--------|------------|--------|
| 01 | [Results record schema and metadata](01-results-record-schema-and-metadata.md) | ⬜ Not started | none | 02, 03, 04 |
| 02 | [JSON-lines history writer](02-jsonlines-history-writer.md) | ⬜ Not started | 01 | 04 |
| 03 | [Optional internal SQLite sink](03-optional-internal-sqlite-sink.md) | ⬜ Not started | 01 | 04 |
| 04 | [Shared `PerfRecorder` helper](04-shared-perf-recorder-helper.md) | ⬜ Not started | 02, 03 | 05 |
| 05 | [Migrate redirect baseline to the recorder](05-migrate-redirect-baseline-to-recorder.md) | ⬜ Not started | 04 | none |

## Key constraints

- The store is **test/ops tooling, outside the command model**. It is never
  reachable through `CommandRegistry` and a perf-results table is never added to
  the `db.*` allowlist (`links`, `click_events`, `jobs`) - see
  [plan.md SC1](/docs/roadmap/0008-performance-and-load-testing/plan.md). The
  optional SQLite sink is its own database file written directly by the harness.
- **Release-only.** A Debug build records nothing and prints
  `skipped: not an optimized build` (SC2). Debug numbers would poison the trend.
- Every record carries at least the
  [SC4](/docs/roadmap/0008-performance-and-load-testing/plan.md) fields, with
  **explicit units** on every metric, including a **declared**
  `hardware_class` ([SC11](/docs/roadmap/0008-performance-and-load-testing/plan.md))
  that is separate from the free-text `machine`/`cpu` string; comparisons never
  cross hardware classes.
- **No secrets/PII** in any record (SC7): no analytics salt, DSN password, token,
  raw client id, or raw IP; machine/CPU is a coarse hardware class.
- JSON is hand-written/scanned per `CLAUDE.md` - no new JSON library.
- `cpp-expert` implements the support library; `testing-expert` reviews the
  schema's fitness for trend analysis; `app-architect` (this milestone) specifies
  only (SC10).
