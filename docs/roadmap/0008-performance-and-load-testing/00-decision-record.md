# Milestone 0008 - Decision Record

Short, focused rationale for the four decisions that are not obvious from
[plan.md](/docs/roadmap/0008-performance-and-load-testing/plan.md). Everything
else lives in plan.md's Background and Shared contracts.

## 1. JSON-lines as the canonical history sink; SQLite optional

**Decision.** The results-history / trace store is an **append-only JSON-lines
file** (`tests/perf/history/perf_history.jsonl`, one record per line) as the
canonical sink, with an **optional internal SQLite file** as a secondary sink for
richer local querying.

**Why JSON-lines first.**

- It generalises the existing model with the least friction. Today's
  `tests/perf/redirect/baseline.json` is one hand-written JSON snapshot; a
  JSON-lines history is just "the same record, appended once per run", so the
  redirect guard's parser and semantics carry over (Task 01.0 subtask 05).
- It is diffable and reviewable in a PR, and publishes trivially as a CI artifact
  or a job-summary table - no database service to stand up on a runner.
- It needs no schema migration as metrics evolve: a new metric is a new key in
  the `metrics` object; old records simply lack it.
- The project already parses JSON by hand (`core/utils.hpp`, and the redirect
  guard's own tiny number-finder); no new JSON library is pulled in.

**Why SQLite is only optional.**

- A relational store is genuinely nicer for "last 50 runs of benchmark X on CPU
  class Y" queries, so it is offered as a secondary sink the trend tool can read.
- But it must be a **separate database file written directly by the harness** via
  `sqlite3`/SOCI - never the production store, never through any port that feeds
  the command layer.

**The hard boundary (plan.md SC1).** Neither sink may be exposed through
`CommandRegistry`, and a perf-results table must **never** be added to the
`db.*` table allowlist, which is exactly `links`, `click_events`, `jobs` per
`CLAUDE.md`. The results store is test/ops tooling. If convenience ever tempts
someone to "just query it through `db.query`", the answer is no: it is not one of
the three allowlisted tables and exposing it would widen the command surface the
allowlist exists to constrain.

## 2. A new `load` CTest label, not an overloaded `perf`

**Decision.** High-load / stream-of-URL-creation tests get a **new `load` CTest
label**; latency benchmarks keep the existing **`perf`** label. Both are excluded
from the default `-L "unit|contract|integration|e2e"` union, and `load` is also
excluded from `perf`.

**Why not reuse `perf`.**

- Different runtimes and timeouts. A `perf` latency guard finishes in seconds
  under `TIMEOUT 300`; a sustained/bursty load run deliberately runs for a
  longer window and needs a larger timeout. Mixing them means either the load
  timeout bloats the whole `perf` suite or the load tests are under-budgeted.
- Different failure semantics. Latency guards compare against a normalised
  baseline; load tests assert on a degradation curve, error rate, queue-drop
  behaviour and rate-limit engagement. Separate labels keep each suite's
  advisory checks legible.
- Selectivity. A maintainer wanting the quick latency pass runs `-L perf`
  without paying for the long load window; a capacity run uses `-L load`.

Both labels follow the identical registration mechanics
(`register_labeled_cpp_tests`, `RUN_SERIAL TRUE`, a `TIMEOUT`), so this adds a
list and a label, not a new mechanism (plan.md SC3, SC6).

## 3. In-process load generation for CI; `wrk`/`hey` for manual socket runs

**Decision.** The CI-facing high-load tests drive the **real**
`Router`/`CommandRegistry` **in-process** (no socket, no spawned server),
exactly as `redirect_fast_path_guard.cpp` drives the real router today. The
socket-level load tool is a **manual** `wrk`/`hey` script run against
`127.0.0.1`.

**Why in-process for CI.**

- Deterministic and portable: no port binding, no flaky socket setup, runs on any
  CI runner, and the measured surface is the application's own dispatch path
  rather than the kernel's TCP stack and a load-generator's own overhead.
- It matches the proven pattern already in the tree and reuses the same
  calibration-normalisation so numbers are comparable across runners.

**Why `wrk`/`hey` stays manual.**

- Socket-level throughput at high concurrency is exactly what `docs/benchmarking.md`
  already uses `wrk`/`hey` for, against `127.0.0.1`. It is valuable but
  environment-sensitive and not something to gate CI on.
- Framing: these runs are **capacity engineering of the project's own service in
  its own test environment**, pointed at loopback - not an attack on a third
  party. The script never targets a non-loopback host (plan.md SC9).

## 4. Why this milestone owns the analytics perf placeholders

**Decision.** Turning the three analytics placeholder benchmarks
(`queue_overflow_redirect_tail_latency.cpp`,
`redirect_analytics_enabled_vs_disabled.cpp`,
`worker_batch_insert_throughput.cpp`) into real measurements is an **in-scope
deliverable** of this milestone (Task 02.0 subtask 04).

**Why here and not 0006.** Both `tests/perf/README.md` and
[0006 subtask 07.0/30](/docs/roadmap/0006-unified-command-model-and-tui/07.0-tests-and-conformance/30-perf-label-registration.md)
explicitly deferred the work: 0006 only *registered* the placeholders under the
`perf` label so the nightly run had something to match, and recorded under "Out
of scope / risks" that making them meaningful is "owned by the analytics
milestone, not 0006." No "analytics milestone" existed to inherit that TODO until
now. This milestone is it, and it closes the TODO on purpose rather than letting
it drift. Doing so here also lets the analytics benchmarks write through the same
Task 01.0 recorder as every other benchmark, so their numbers join the same trend
line instead of being a one-off.

## 5. A declared `hardware_class` tag, and exactly one gated class

**Decision.** Every record carries a `hardware_class` field - a stable tag the
operator or CI declares (e.g. `macbook-air-i5`, `macbook-pro-i7`,
`gh-actions-ubuntu-24.04`), separate from the free-text `cpu` string. All
comparison (the trend tool, any baseline/gate check) groups strictly by
`benchmark` + `build_type` + `hardware_class`. Exactly one class - the nightly
CI runner's - ever carries a committed baseline or a hard gate; every other
class's records are self-relative local trend data only. See
[plan.md SC11](/docs/roadmap/0008-performance-and-load-testing/plan.md).

**Why not just rely on `calibration_ns` normalisation.** The redirect guard
already divides measured latency by a CPU calibration figure specifically to
reduce cross-machine noise, and that mechanism is kept. But the calibration
loop is a tight arithmetic loop - a decent proxy for raw clock speed, a poor
proxy for the memory-access, syscall, and cache behaviour that actually
dominates redirect and create-link latency. Two machines with an identical
calibration figure can still disagree on real latency ratios. Normalisation
reduces noise within a class; it does not license comparing *across* classes.

**Why a declared tag, not an auto-detected one.** The OS can report a CPU model
string, but there is no reliable, portable way to turn that into "this is a
MacBook Air i5" versus "this is a MacBook Pro i7" versus "this is this week's
GitHub Actions runner" - model strings vary by OS-reporting quirks even for the
same physical machine. So the tag is something the operator or the CI workflow
sets explicitly (an environment variable); run-metadata capture falls back to a
best-effort auto-derived string only so a run is never silently dropped, but an
undeclared class never qualifies for baseline comparison or a gate.

**Why only one class is ever gated.** Comparing a MacBook Air run against a
MacBook Pro run, or either against CI, produces a number that looks like a
regression but is actually just "a different machine" - exactly the confusion
this milestone exists to prevent. The standard answer, and the one this
milestone adopts, is to pick the one environment that is reproducible enough to
gate on (the CI runner class) and treat every other machine's numbers as useful
*only* to the person running them, for tracking their own machine's trend
across their own commits - never as a build-failing signal and never as a
number compared against anyone else's hardware.
