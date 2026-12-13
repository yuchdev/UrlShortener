# Task 04.0 - Trend reporting and CI wiring

**Parent milestone:** [Milestone 0008 - Performance and Load Testing](/docs/roadmap/0008-performance-and-load-testing/plan.md)
**Status:** ⬜ Not started

## Scope

Make the history store useful and wire the new tests into the build and CI
without changing the advisory-by-default posture. This task delivers:

- a **trend/regression reporting tool** under `tools/` that reads the Task 01.0
  history store and renders a regression/trend markdown table (CI job-summary
  style, like the redirect guard's existing table-publish step);
- the **`load` label + `sources.cmake` / `CMakeLists.txt` wiring specification**
  (the new `LOAD_SOURCES` list, the `register_labeled_cpp_tests` call, and the
  serial/timeout loop) - **described** here for `cpp-expert`, not performed by
  `app-architect`;
- **nightly workflow updates**: run the `load` suite advisory-first and publish
  the trend table, with the gate-promotion path documented but not enabled.

## Subtasks

| # | Document | Status | Depends on | Blocks |
|---|----------|--------|------------|--------|
| 01 | [Trend / regression reporting tool](01-trend-regression-reporting-tool.md) | ⬜ Not started | 01.0/02 | 03 |
| 02 | [`load` label + `sources.cmake` wiring](02-load-label-and-sources-cmake-wiring.md) | ⬜ Not started | 03.0/01 | 03 |
| 03 | [Nightly workflow: advisory + gate-promotion path](03-nightly-workflow-advisory-and-gate-path.md) | ⬜ Not started | 01, 02 | none |

## Key constraints

- The trend tool reads the history store **directly** (JSON-lines canonical,
  optional SQLite); it never touches `CommandRegistry` or `db.*` (SC1).
- CI stays **non-blocking** (`continue-on-error: true`, `ctest … || true`,
  `URLSHORTENER_PERF_GATE` unset); gate promotion is a separate, reviewed,
  per-check change (SC8) - this task documents the path, it does not enable it.
- The `load` label is excluded from the default union **and** from `perf` (SC3);
  `RUN_SERIAL TRUE` + a larger `TIMEOUT` than `perf`.
- Only like-for-like records are compared: same `build_type` and the same
  **declared** `hardware_class`
  ([SC11](/docs/roadmap/0008-performance-and-load-testing/plan.md)) - the tool
  must not trend a Release record against a Debug one or across hardware
  classes, and only the CI-declared class ever carries a committed baseline or
  a hard gate (SC2, SC4, SC11).
- No secrets/PII in the tool's output (SC7).
- `cpp-expert` implements the tool and all CMake/workflow edits; `testing-expert`
  reviews the regression logic; `app-architect` specifies only (SC10).
