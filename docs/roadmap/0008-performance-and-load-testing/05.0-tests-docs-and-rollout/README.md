# Task 05.0 - Tests, docs, and rollout

**Parent milestone:** [Milestone 0008 - Performance and Load Testing](/docs/roadmap/0008-performance-and-load-testing/plan.md)
**Status:** ⬜ Not started

## Scope

Reconcile the three normative test/benchmark documents with the new contract and
run the final acceptance pass. By this task the code exists (Tasks 01.0-04.0);
this task makes the docs tell the truth about it and verifies the milestone's
global acceptance criteria.

Documents brought into line:

- `docs/testing/README.md` §3.5 - add the `load` label row and the history-store
  note;
- `tests/perf/README.md` - the history store, the `PerfRecorder`, the `load`
  label, the lifted analytics-placeholder caveat, and the gate-promotion path;
- `docs/benchmarking.md` - a new "Historical trace" section tying the baseline
  tables to the append-only history.

## Subtasks

| # | Document | Status | Depends on | Blocks |
|---|----------|--------|------------|--------|
| 01 | [Update testing README §3.5 and tests/perf/README.md](01-update-testing-and-perf-readme.md) | ⬜ Not started | 04.0 | 03 |
| 02 | [Update benchmarking methodology](02-update-benchmarking-methodology.md) | ⬜ Not started | 04.0 | 03 |
| 03 | [Final acceptance pass](03-final-acceptance-pass.md) | ⬜ Not started | 01, 02 | none |

## Key constraints

- Docs must describe exactly what was built; no aspirational claims. If a
  subtask in 01.0-04.0 landed differently from its spec, the doc reflects the
  built reality and the plan/status are annotated.
- The `perf` vs `load` label split, the advisory-by-default posture, and the
  store-is-outside-the-command-model boundary (SC1) must be stated consistently
  across all three documents and `CLAUDE.md`'s existing conventions.
- No secrets/PII in any example or sample output (SC7).
- `docs-updater`/`cpp-expert` perform doc edits; `testing-expert` confirms the
  acceptance pass; `app-architect` specifies only (SC10).
