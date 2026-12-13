# 01 - Trend / regression reporting tool

**Parent task:** 04.0 Trend reporting and CI wiring
**State:** ⬜ Not started
**Depends on:** 01.0/02 (JSON-lines history writer)
**Blocks:** 03 (nightly workflow)

## Objective

Provide a small tool that reads the Task 01.0 history store and renders a
regression/trend table a maintainer or CI job can read - surfacing whether a
benchmark's p99/throughput has moved over recent runs. This is what turns an
append-only log into an actionable trend line. Tool handed to `cpp-expert`.

## Files to add

```text
tools/perf_trend_report.py        # reads history, renders regression/trend markdown table
```

Python is chosen to match existing repo tooling (`tools/conformance_lint.py`,
`tools/sqlite_state_assert.py`); it stays outside the C++ build and is not a
CTest target.

## Requirements

1. Read the canonical JSON-lines history
   (`tests/perf/history/perf_history.jsonl`, path configurable) and, optionally,
   the SQLite sink when present. Group records by `benchmark`, `build_type`, and
   the declared `hardware_class` so unrelated records are never trended
   together (SC2/SC4/SC11); an `auto:`-prefixed (undeclared) class is shown in
   the trend table for visibility but is never used as a baseline/gate
   comparison point.
2. For each benchmark, render a markdown table of the last N runs with the key
   metrics (p50/p95/p99, throughput, error_rate as applicable) and a delta vs the
   previous run and vs a rolling median, flagging a **regression** when a metric
   worsens beyond a configurable tolerance (default aligned with the redirect
   guard's +25 % p50 / +40 % p99).
3. Output is a markdown table suitable for appending to `$GITHUB_STEP_SUMMARY`,
   matching the redirect guard's existing table-publish style. The tool itself is
   advisory: it prints and exits 0; it never fails CI (gating is SC8, a separate
   decision).
4. Only compare normalised figures where calibration is present
   (`measured / calibration_ns`), so a faster/slower runner is not mistaken for a
   regression - the same normalisation the redirect guard uses.
5. Robust to a missing/empty history file (prints "no history yet", exits 0) and
   to records missing an optional metric (skips that column).
6. No secrets/PII in output (SC7) - it only reformats records already guaranteed
   clean by Task 01.0.

## Constraints

- Reads the store **directly**; never through `CommandRegistry` / `db.*` (SC1).
- Advisory; never fails CI by itself.
- `python3 -I` friendly, consistent with the repo's other Python tools.
- `cpp-expert` implements; `testing-expert` reviews the regression-detection
  logic and tolerances; `app-architect` specifies.

## Success criteria

- [ ] `tools/perf_trend_report.py` reads the JSON-lines history and renders a
      per-benchmark last-N-runs table with deltas and regression flags.
- [ ] Records are grouped by `benchmark` + `build_type` + declared
      `hardware_class`; Release is never trended against Debug or across
      hardware classes, and an `auto:`-derived class never substitutes for a
      declared one in a gate (SC11).
- [ ] Comparison uses calibration-normalised figures where available.
- [ ] Empty/missing history and missing optional metrics are handled gracefully
      (exit 0).
- [ ] Output is job-summary-ready markdown; no secret/PII appears.
