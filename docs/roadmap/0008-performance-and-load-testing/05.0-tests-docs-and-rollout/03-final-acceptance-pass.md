# 03 - Final acceptance pass

**Parent task:** 05.0 Tests, docs, and rollout
**State:** ⬜ Not started
**Depends on:** 01 (docs), 02 (benchmarking doc)
**Blocks:** none

## Objective

Verify the milestone's
[global acceptance criteria](/docs/roadmap/0008-performance-and-load-testing/plan.md)
against the built code, flip `status.md` entries to their real states, and record
evidence. Verification handed to `testing-expert`, coordinated by `app-architect`.

## Files to modify

```text
docs/roadmap/0008-performance-and-load-testing/status.md    # real per-task status + test counts + evidence
```

(plus annotations to `plan.md` only if a subtask landed differently from its
spec).

## Requirements

1. Build Release and confirm:
   - `ctest -N -L perf` lists the full perf set (redirect guard + create +
     dispatch + cache + the three now-real analytics benchmarks);
   - `ctest -N -L load` lists the Task 03.0 load tests;
   - neither label is in the default `-L "unit|contract|integration|e2e"` union,
     and `load` is not in `perf`.
2. Run `-L perf` and `-L load` on Release and confirm each benchmark either
   measures-and-records or skips cleanly (Debug skip message, unavailable-backend
   skip, absent-limiter skip) - and that a Debug build records nothing.
3. Confirm each benchmark appended a record to the JSON-lines history with the
   SC4 fields and units, and that `tools/perf_trend_report.py` renders a table
   from it. Confirm the optional SQLite sink only appears under its env gate.
4. Confirm the store boundary (SC1): no command descriptor, no `db.*` allowlist
   entry references the perf store; the allowlist is still exactly `links`,
   `click_events`, `jobs`.
5. Confirm no secret/salt/token/raw-id/raw-IP appears in any record, benchmark
   output, or the trend report (SC7); run the repo's secret scan over the new
   files.
6. Confirm the nightly workflow runs both labels advisory (`|| true`,
   `continue-on-error: true`, gate unset) and publishes the trend table; confirm
   the gate-promotion path is documented but not enabled.
7. Confirm no product source under `src/`/`include/` changed (only tests, tools,
   docs, CMake, workflow).
8. Update `status.md`: per-task status markers, real test counts, and a short
   evidence note (commands run, what passed/skipped). Annotate `plan.md` where a
   subtask diverged from spec.

## Constraints

- Verify against the built reality; do not assert criteria that were not met -
  leave them unchecked with a note instead.
- Never reconfigure an existing build tree to make a check pass; build only.
- `testing-expert` verifies; `app-architect` records; `cpp-expert` fixes any gap
  found.

## Success criteria

- [ ] Every global acceptance criterion in `plan.md` is checked or annotated with
      why it is deferred.
- [ ] `status.md` reflects real per-task status, test counts, and evidence.
- [ ] The `db.*` allowlist is unchanged (SC1) and the secret scan is clean (SC7).
- [ ] No product source under `src/`/`include/` was modified by the milestone.
- [ ] The nightly workflow is advisory for both labels and publishes the trend
      table; gate promotion is documented, not enabled.
