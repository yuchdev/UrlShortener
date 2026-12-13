# 03 - Nightly workflow: advisory run + gate-promotion path

**Parent task:** 04.0 Trend reporting and CI wiring
**State:** ⬜ Not started
**Depends on:** 01 (trend tool), 02 (load label wiring)
**Blocks:** none

## Objective

Extend the nightly advisory performance workflow to also run the new `load` suite
and publish the trend table - while keeping the whole job non-blocking by
default and documenting (not enabling) the gate-promotion path. Workflow edit
handed to `cpp-expert`.

## Files to modify

```text
.github/workflows/perf-analytics.yml   # add load run + trend-report publish; keep advisory
```

## Requirements

1. Add a step that runs the `load` suite on the same Release build:
   `ctest --test-dir build -L "load" --output-on-failure || true`. Keep the
   existing `-L "perf" || true` step. The job stays `continue-on-error: true` and
   `URLSHORTENER_PERF_GATE` stays **unset** (advisory, SC8). Set
   `URLSHORTENER_PERF_HARDWARE_CLASS` to a fixed, documented value identifying
   this runner class (e.g. `gh-actions-ubuntu-24.04`) on every perf/load step,
   so every record - and the committed baseline it may ever be compared against
   - shares the one class [SC11](/docs/roadmap/0008-performance-and-load-testing/plan.md)
   designates as gate-eligible.
2. Add a step that runs `tools/perf_trend_report.py` against the history store
   produced by the run and appends its markdown table to `$GITHUB_STEP_SUMMARY`,
   alongside the existing redirect-guard table publish. If the history store is
   published as a CI artifact (Task 01.0/02 decision), upload it as an artifact so
   the trend accrues across nightly runs.
3. Keep the existing `permissions: contents: read` least-privilege posture; the
   trend publish and artifact upload need only read + the default artifact scope -
   do not broaden permissions.
4. **Document the gate-promotion path** in the workflow comments and in
   `tests/perf/README.md` (finalised Task 05.0): to promote a specific check to a
   hard gate, add a **separate** job that sets `URLSHORTENER_PERF_GATE=1`, names
   the exact check being gated, and is reviewed as a deliberate change. The
   advisory job is never silently flipped to gating, and a threshold is never
   lowered to make a run pass (SC8).
5. The committed per-benchmark baselines (`baseline.json` and any future ones) are
   still recorded by a human on the nightly runner class, never by this job - the
   `--write-baseline` / `CI=true` refusal is unchanged.
6. No secret/salt/token is echoed by any step (SC7); the analytics benchmarks and
   trend tool already guarantee clean output.

## Constraints

- Advisory by default; `continue-on-error: true`; `|| true`; gate unset (SC8).
- Least-privilege permissions unchanged.
- `cpp-expert` edits the workflow YAML; `app-architect` specifies;
  `testing-expert` reviews that the advisory posture and gate-promotion path are
  correct.

## Success criteria

- [ ] The nightly workflow runs both `-L perf` and `-L load` on Release,
      non-blocking (`|| true`, `continue-on-error: true`, gate unset).
- [ ] It publishes the trend table (and, per the Task 01.0 decision, uploads the
      history store as an artifact) to the job summary.
- [ ] Permissions stay least-privilege; no secret is echoed.
- [ ] The gate-promotion path is documented in the workflow and
      `tests/perf/README.md`, and is **not** enabled.
- [ ] The human-only `--write-baseline` / `CI=true` refusal is unchanged.
- [ ] The workflow sets `URLSHORTENER_PERF_HARDWARE_CLASS` to a fixed,
      documented value on every perf/load step, matching the one class SC11
      designates as gate-eligible.
