# 01 - Results record schema and run-metadata capture

**Parent task:** 01.0 Results-history / trace store
**State:** ⬜ Not started
**Depends on:** none
**Blocks:** 02 (writer), 03 (SQLite sink), 04 (recorder)

## Objective

Define the in-memory record type that every perf/load benchmark produces, and
the run-metadata capture that fills the environment fields. This is the shared
vocabulary the writer, the SQLite sink, the recorder, and the trend tool all
agree on. New backend/harness code handed to `cpp-expert`.

## Files to add

```text
tests/perf/support/perf_record.hpp      # PerfRecord + PerfMetric structs, field contract
tests/perf/support/run_metadata.hpp     # RunMetadata + capture function
tests/perf/support/run_metadata.cpp     # implementation (git/build-type/machine/cpu capture)
```

Plus wiring (handed to `cpp-expert`, specified in Task 04.0 subtask 02):

```text
sources.cmake                           # support files join a support library, not a test target
```

## Requirements

1. Define `PerfRecord` carrying at least the
   [SC4](/docs/roadmap/0008-performance-and-load-testing/plan.md) fields:
   `recorded_at` (ISO-8601 UTC), `git_commit`, `git_branch`, `build_type`,
   `machine`, `cpu`, `hardware_class`, `calibration_ns`, `benchmark` (stable
   scenario name), and a `metrics` collection.
2. Define `PerfMetric` as a `{ name, value, unit }` triple so every number is
   self-describing (e.g. `{"p99", 1234.5, "ns"}`, `{"throughput", 48000.0,
   "ops_per_s"}`, `{"error_rate", 0.0, "fraction"}`, `{"queue_drops", 17,
   "count"}`). No bare numbers without a unit.
3. Define `RunMetadata` and a capture function that fills the environment fields:
   git commit SHA and branch (read from the environment / a build-time define, or
   `git` invoked once at startup - must degrade to `unknown` gracefully, never
   abort a benchmark), build type (`Release`/`Debug` from `NDEBUG`), a coarse
   machine/CPU identifier, and `hardware_class` (see requirement 4).
4. `hardware_class` is a **declared** tag, not an auto-detected guess
   ([SC11](/docs/roadmap/0008-performance-and-load-testing/plan.md)): capture
   reads it from an environment variable (e.g.
   `URLSHORTENER_PERF_HARDWARE_CLASS`); when unset, fall back to a best-effort
   string derived from the OS/CPU report (e.g. `sysctl machdep.cpu.brand_string`
   on macOS, `/proc/cpuinfo` on Linux), visibly marked as auto-derived (e.g.
   `auto:<cpu string>`) so a run is never dropped for lacking the tag. Document,
   alongside the record, that only an explicitly declared class (never an
   `auto:`-prefixed one) is eligible for baseline comparison or a gate - the
   trend tool (Task 04.0/01) and any future gate check must honour this
   distinction.
5. `build_type` must reflect the actual build: a Debug build is recorded as
   `Debug` only in memory for the skip message; per SC2 a Debug run does not reach
   the writer at all. Only `Release` records are persisted.
6. Provide a stable string serialisation contract for one record as a single JSON
   object (used by subtask 02 to write one line). Document the exact key names so
   the redirect guard's existing `baseline.json` keys
   (`calibration_ns`, per-scenario `p50_ns`/`p95_ns`/`p99_ns`/`n`) map onto
   `PerfMetric`s without ambiguity (subtask 05 relies on this).
7. Doxygen on every struct, field, and function per the coding standard,
   including the lifetime contract for any reference-capturing helper.

## Constraints

- No secrets/PII (SC7): the capture function must never read or embed the
  analytics salt, a DSN, a token, or a hostname that would identify an operator
  where sensitive; `cpu`/`machine` is a hardware class string, not an FQDN.
  Reuse `observability::redactSecretValue` conventions if any config string is
  ever folded into a notes field.
- Header-only structs where reasonable; the capture `.cpp` holds only the
  environment-reading logic.
- No new JSON library - serialisation is hand-written (`CLAUDE.md`).
- `cpp-expert` implements; `app-architect` specifies; `testing-expert` confirms
  the schema is sufficient for trend analysis.

## Success criteria

- [ ] `PerfRecord` and `PerfMetric` exist with the SC4 fields and
      self-describing units.
- [ ] `RunMetadata` capture fills git/build-type/machine/cpu, degrading to
      `unknown` instead of aborting when `git` or an env var is absent.
- [ ] The single-record JSON serialisation contract is documented with exact key
      names, and the mapping from `baseline.json`'s keys is written down.
- [ ] `hardware_class` is captured as a declared tag (env var) with a visibly
      marked auto-derived fallback, and the auto-derived form is documented as
      ineligible for baseline/gate comparison (SC11).
- [ ] No secret, salt, DSN, token, or operator-identifying hostname can enter a
      record.
- [ ] Full Doxygen on every new entity; builds clean under the project
      `.clang-tidy`/`.clang-format`.
