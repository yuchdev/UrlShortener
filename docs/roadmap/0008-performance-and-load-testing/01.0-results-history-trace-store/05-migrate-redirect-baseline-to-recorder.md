# 05 - Migrate the redirect baseline to the recorder

**Parent task:** 01.0 Results-history / trace store
**State:** ⬜ Not started
**Depends on:** 04 (recorder)
**Blocks:** none

## Objective

Prove the Task 01.0 store generalises the existing single-snapshot model by
having the redirect fast-path guard also emit a `PerfRecord` through the
`PerfRecorder` on each run - without changing any of its existing baseline
comparison, calibration, or advisory/gate semantics. This is the bridge from
"one committed snapshot" to "a trend line". Change handed to `cpp-expert`.

## Files to modify

```text
tests/perf/redirect/redirect_fast_path_guard.cpp   # also record each scenario via PerfRecorder
```

`tests/perf/redirect/baseline.json` is **kept as-is** - it remains the committed
baseline the guard compares against. This subtask adds a history record; it does
not replace the baseline.

## Requirements

1. After the guard computes its reported pass (the median-of-medians it already
   prints in its markdown table), it records one `PerfRecord` per scenario
   (`root_cache_hit`, `root_cache_miss_repo_hit`, `prefixed_cache_hit`,
   `prefixed_cache_miss_repo_hit`, `root_404`) through the recorder, carrying
   `calibration_ns`, the captured `hardware_class` (declared or auto-derived per
   [SC11](/docs/roadmap/0008-performance-and-load-testing/plan.md)), and the
   scenario's `p50_ns`/`p95_ns`/`p99_ns`/`n` as `PerfMetric`s with units - the
   exact mapping documented in subtask 01.
2. All existing behaviour is preserved unchanged: the Debug skip, the
   calibration-normalised comparison against `baseline.json` via
   `PERF_BASELINE_PATH`, the self-spread `UNRELIABLE` suppression, the
   C-registry-presence ratio check, the `--write-baseline` human-only path (still
   refusing under `CI=true`), and the advisory/`URLSHORTENER_PERF_GATE=1` gate
   semantics. Recording is additive and best-effort.
3. The guard uses the recorder's `skip_if_not_release()` so the Debug path stays
   byte-for-byte `skipped: not an optimized build`.
4. Recording failure never changes the guard's exit code (SC8).
5. Document, in `tests/perf/README.md` (finalised in Task 05.0), that the
   committed `baseline.json` snapshot and the appended history record coexist: the
   baseline is the comparison anchor, the history is the trend.
6. `baseline.json` is understood, per
   [SC11](/docs/roadmap/0008-performance-and-load-testing/plan.md), to represent
   exactly one declared `hardware_class` (the nightly CI runner's). This subtask
   does not need to add a runtime check that refuses the comparison on a
   mismatched class - that enforcement lives in the trend tool and any future
   gate (Task 04.0) - but recording `hardware_class` alongside the existing
   comparison makes a future mismatch detectable instead of silent.

## Constraints

- Do not alter the measured scenarios, the thresholds, or the baseline file -
  this subtask only *also* records.
- Keep the guard a standalone `main()` (no Boost.Test), as today.
- `cpp-expert` implements; `app-architect` specifies; `testing-expert` confirms
  the guard's existing checks still behave identically.

## Success criteria

- [ ] A Release run of `redirect__redirect_fast_path_guard` appends one history
      record per scenario while printing the same table and applying the same
      advisory/gate checks as before.
- [ ] `baseline.json` is unchanged and still drives the C-baseline comparison.
- [ ] A Debug run still prints `skipped: not an optimized build` and records
      nothing.
- [ ] `--write-baseline` still refuses under `CI=true` and still writes only the
      snapshot (not the history).
- [ ] Recording failure does not change the guard's exit code.
- [ ] The recorded `PerfRecord` includes the captured `hardware_class` alongside
      `calibration_ns` (SC11).
