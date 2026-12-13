# 04 - Shared `PerfRecorder` helper

**Parent task:** 01.0 Results-history / trace store
**State:** ⬜ Not started
**Depends on:** 02 (JSON-lines writer), 03 (SQLite sink)
**Blocks:** 05 (redirect migration)

## Objective

Provide the one helper every perf and load benchmark links against to turn its
measured numbers into a `PerfRecord` (subtask 01) and fan it out to the enabled
sinks (JSON-lines always, SQLite optionally). This is the single integration
point so no benchmark re-implements metadata capture or serialisation. New
support library handed to `cpp-expert`.

## Files to add

```text
tests/perf/support/perf_recorder.hpp
tests/perf/support/perf_recorder.cpp
```

These, with subtasks 01-03, form a small support **library** (not a test target)
that benchmark executables link against. Its `sources.cmake` registration is
specified in Task 04.0 subtask 02 and performed by `cpp-expert`.

## Requirements

1. `PerfRecorder` exposes a minimal API: construct once (captures `RunMetadata`
   and `calibration_ns`), then `record(benchmark_name, metrics)` builds a
   `PerfRecord` and appends it to each enabled sink. A convenience overload
   accepts the `{p50,p95,p99}` latency triple used by most latency benchmarks.
2. The recorder owns sink selection: the JSON-lines writer is always active; the
   SQLite sink is active only when `URLSHORTENER_PERF_SQLITE=1` (subtask 03). A
   benchmark never constructs a sink directly.
3. **Release-only (SC2).** The recorder provides a single
   `skip_if_not_release()` (or equivalent) that prints
   `skipped: not an optimized build` and signals the caller to exit 0 on a Debug
   build, so every benchmark gets the identical skip behaviour the redirect guard
   has today without copy-pasting it.
4. `record()` is best-effort: a sink failure is swallowed to a stderr note and
   never changes the benchmark's advisory exit code (SC8 keeps gating a separate,
   explicit decision; persistence failure is never a gate).
5. Document, in the header, the intended call sequence for a benchmark:
   `skip_if_not_release` → warm-up → ≥3 measured runs → compute median+variance
   (SC5) → `record(...)` → advisory checks → exit. This is the contract Task 02.0
   and 03.0 benchmarks follow.
6. Full Doxygen, including the lifetime contract (the recorder holds its sinks for
   its own lifetime; benchmarks construct it on the stack in `main`).

## Constraints

- One recorder, one metadata capture, one serialisation path - no benchmark
  duplicates these.
- No secrets/PII (SC7); the recorder only forwards `PerfRecord`s already
  guaranteed clean by subtask 01.
- `cpp-expert` implements; `app-architect` specifies; `testing-expert` reviews the
  API's ergonomics for the benchmarks in Tasks 02.0/03.0.

## Success criteria

- [ ] A benchmark can, in a few lines, capture metadata once and record one or
      more scenarios; JSON-lines always receives them, SQLite only under the env
      var.
- [ ] `skip_if_not_release()` reproduces the exact `skipped: not an optimized
      build` behaviour on Debug.
- [ ] A sink failure never changes a benchmark's advisory exit code.
- [ ] The header documents the warm-up → ≥3 runs → median+variance → record →
      advisory-checks call sequence (SC5).
- [ ] Full Doxygen; builds clean.
