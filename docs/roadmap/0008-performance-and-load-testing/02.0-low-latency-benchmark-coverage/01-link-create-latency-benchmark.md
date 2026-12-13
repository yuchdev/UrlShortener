# 01 - Link-create latency benchmark

**Parent task:** 02.0 Low-latency benchmark coverage
**State:** ⬜ Not started
**Depends on:** 01.0/04 (PerfRecorder)
**Blocks:** none

## Objective

Add a real, Release-only latency benchmark for the link-creation path -
`POST /api/v1/links` as served by the `link.create` command - measured in-process
through the real `Router`, the way `redirect_fast_path_guard.cpp` measures
redirects. New benchmark handed to `cpp-expert`.

## Files to add

```text
tests/perf/create/link_create_latency.cpp
```

## Requirements

1. Build the real application router
   (`RouterBuilder::buildApplicationRouter()`) and dispatch prepared
   `POST /api/v1/links` requests with valid JSON bodies (unique synthetic target
   URLs and, in a second scenario, a client-supplied slug), measuring per-request
   dispatch latency. Measure against the default in-memory backend; the per-
   backend cache dimension is subtask 03's job.
2. Scenarios: (a) create with a generated slug, (b) create with a client slug,
   and (c) a create that is rejected early (e.g. duplicate slug `409` or invalid
   URL `400`) so the validation/error path's latency is also tracked - error-path
   latency matters for abuse resilience (links to Task 03.0).
3. Follow SC5: warm-up, ≥3 measured runs, report median + variance, identical
   synthetic dataset each run. Reuse the redirect guard's CPU calibration
   normalisation so numbers are comparable across runners.
4. Record each scenario through the `PerfRecorder` (`p50`/`p95`/`p99` in ns, plus
   sample count); use `skip_if_not_release()` for the Debug skip.
5. Advisory only: print a markdown table; exit 0 on regression unless a future,
   explicitly-gated check is added. Mark `UNRELIABLE` and suppress any gate check
   when the self-spread exceeds the reliability threshold (SC5), mirroring the
   redirect guard.
6. Each measured create must be a genuine create against a clean, pre-sized
   dataset so the repository hash maps are realistically sized (reuse the
   redirect guard's dataset-seeding approach); do not let successive creates grow
   unboundedly within a timed region in a way that changes the measured cost
   mid-run - document how the dataset is reset/sized between runs.

## Constraints

- In-process, real router, no socket; standalone `main()`, no Boost.Test.
- Release-only; `perf` label; `RUN_SERIAL`; `TIMEOUT 300`.
- Synthetic targets only; never a real external URL; no secrets/PII (SC7).
- `cpp-expert` implements; `testing-expert` reviews scenario coverage and the
  reliability threshold; `app-architect` specifies only.

## Success criteria

- [ ] `perf__link_create_latency` (or `create__link_create_latency` per the
      `<parent_dir>__<stem>` rule) measures generated-slug, client-slug, and
      rejected-create scenarios in-process through the real router.
- [ ] It records p50/p95/p99 (ns) per scenario through the `PerfRecorder`.
- [ ] A Debug build prints `skipped: not an optimized build` and exits 0.
- [ ] Advisory: a regression exits 0; an unreliable run is marked and suppresses
      any gate check.
- [ ] The dataset sizing/reset between runs is documented and identical across
      the ≥3 runs.
