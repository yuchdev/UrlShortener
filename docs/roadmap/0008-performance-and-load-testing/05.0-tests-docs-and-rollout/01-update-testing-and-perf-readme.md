# 01 - Update testing README §3.5 and `tests/perf/README.md`

**Parent task:** 05.0 Tests, docs, and rollout
**State:** ⬜ Not started
**Depends on:** 04.0 (label + tool exist)
**Blocks:** 03 (acceptance pass)

## Objective

Bring the two performance-test reference docs in line with what Tasks 01.0-04.0
built: the history store, the shared recorder, the new `load` label, the lifted
analytics-placeholder caveat, and the gate-promotion path. Doc edit handed to
`docs-updater`/`cpp-expert`.

## Files to modify

```text
docs/testing/README.md        # §3.5 Performance and regression tests
tests/perf/README.md          # layout, history store, recorder, load label, analytics caveat
```

## Requirements

1. **`docs/testing/README.md` §3.5:**
   - Add a row/paragraph for the new **`load`** label: location `tests/load/`,
     scope (high-load / stream-of-URL-creation, queue overflow, rate limiter),
     excluded from the default union **and** from `perf`, Release-only, advisory,
     `RUN_SERIAL`, larger `TIMEOUT`.
   - Note that both `perf` and `load` benchmarks write to the results-history /
     trace store via the shared recorder, and that the store is **outside the
     command model** (never `db.*`, SC1).
   - Keep the existing redirect-guard and `commands__80` wording accurate.
2. **`tests/perf/README.md`:**
   - Update the layout tree to include `support/`, `history/`, `create/`,
     `dispatch/`, `cache/`, and a pointer to `tests/load/`.
   - Replace the "placeholders … Do not add real benchmark logic here" note:
     state that this milestone (0008) turned the three analytics benchmarks into
     real measurements and that new benchmarks record through the `PerfRecorder`.
   - Document the history store: JSON-lines canonical location, the commit-vs-
     artifact decision (Task 01.0/02), the optional SQLite sink and its env gate,
     and that the committed `baseline.json` snapshot and the appended history
     **coexist** (baseline = comparison anchor, history = trend).
   - Document the `load` label alongside `perf` in "How to run".
   - Document the gate-promotion path (separate job, `URLSHORTENER_PERF_GATE=1`,
     named check) and restate that thresholds are never silently relaxed (SC8).
3. Cross-link `docs/benchmarking.md`'s new "Historical trace" section (Task
   05.0/02) and the trend tool `tools/perf_trend_report.py`.
4. Use absolute-from-repo-root links per the roadmap linking convention where a
   specific roadmap doc is referenced.

## Constraints

- Describe only what was built; no aspirational claims (annotate plan/status if a
  subtask diverged).
- No secrets/PII in any sample output (SC7).
- `docs-updater`/`cpp-expert` edit; `app-architect` specifies; `testing-expert`
  confirms accuracy.

## Success criteria

- [ ] §3.5 documents both `perf` and `load`, their exclusion from the default
      union, Release-only/advisory posture, and the history store's command-model
      boundary.
- [ ] `tests/perf/README.md` reflects the new layout, the recorder, the history
      store (JSON-lines + optional SQLite), the baseline/history coexistence, the
      `load` label, and the gate-promotion path.
- [ ] The analytics "do not add real logic" caveat is replaced with the
      now-done statement.
- [ ] Links use the repo-root absolute convention; no secret/PII in examples.
