# 02 - JSON-lines history writer

**Parent task:** 01.0 Results-history / trace store
**State:** ⬜ Not started
**Depends on:** 01 (record schema)
**Blocks:** 04 (recorder)

## Objective

Implement the canonical history sink: an append-only JSON-lines writer that
serialises one `PerfRecord` (subtask 01) to one line and appends it to a history
file. This is the diffable, CI-artifact-friendly trace that the trend tool
(Task 04.0) reads. New harness code handed to `cpp-expert`.

## Files to add

```text
tests/perf/support/jsonl_history_writer.hpp
tests/perf/support/jsonl_history_writer.cpp
tests/perf/history/.gitkeep                 # directory placeholder; see requirement 5
```

## Requirements

1. `JsonlHistoryWriter` appends exactly one line per record: the record's
   single-object JSON serialisation from subtask 01, terminated by `\n`. The file
   is opened in append mode; concurrent writers are not required (perf/load tests
   are `RUN_SERIAL`), but a partially written final line must never corrupt
   earlier lines (append whole-line buffers).
2. The history file path is resolved through a build-time define
   (mirroring the redirect guard's `PERF_BASELINE_PATH` pattern) or an env var
   override - no hardcoded absolute path. Default location:
   `tests/perf/history/perf_history.jsonl`.
3. Writing is **best-effort and never fails a benchmark**: if the file cannot be
   opened, the writer logs a single line to stderr and the benchmark still exits
   on its own advisory logic. A benchmark's pass/fail never depends on whether the
   record was persisted.
4. Per [SC2](/docs/roadmap/0008-performance-and-load-testing/plan.md): the writer
   is only ever called from a Release run. It refuses to write a record whose
   `build_type` is not `Release` (defensive; a Debug run should have skipped
   before reaching here).
5. Decide and document whether `perf_history.jsonl` is committed or
   `.gitignore`d and published only as a CI artifact. Recommended: `.gitignore`
   the local file, publish the CI history as a workflow artifact, and keep only
   the committed per-benchmark *baseline* snapshots (e.g. `baseline.json`) in
   git. Record the decision in `tests/perf/README.md` (Task 05.0).
6. No new JSON library; serialisation reuses subtask 01's hand-written contract.

## Constraints

- No secrets/PII in any written line (SC7) - the writer serialises only the
  `PerfRecord`, which subtask 01 already guarantees is clean.
- Best-effort: a write failure is advisory, never fatal, consistent with the
  project's best-effort analytics culture.
- `cpp-expert` implements; `app-architect` specifies; `testing-expert` reviews.

## Success criteria

- [ ] Appending N records produces N well-formed JSON lines; each line parses
      standalone.
- [ ] A missing/unwritable history file degrades to a stderr note and exit 0,
      never a benchmark failure.
- [ ] The history path comes from a build-time define / env override, never a
      hardcoded absolute path.
- [ ] A non-`Release` record is refused.
- [ ] The commit-vs-artifact decision is documented and the default location is
      `tests/perf/history/perf_history.jsonl`.
