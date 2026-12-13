# Milestone 0008 - Performance and Load Testing

## Background

The URL shortener sells one promise above all others: a **low-latency redirect
fast path**. Today that promise is backed by exactly one real benchmark -
`tests/perf/redirect/redirect_fast_path_guard.cpp` - an in-process,
Release-only, CPU-calibration-normalised timing guard for `GET /{slug}` and
`GET /r/{slug}`, compared against a committed `tests/perf/redirect/baseline.json`
and advisory by default (promotable to a gate via `URLSHORTENER_PERF_GATE=1`).
That one guard is a good pattern, but it is the *only* path with real numbers.
Four other performance-critical paths have **no real benchmark**:

- link creation (`POST /api/v1/links` / the `link.create` command),
- the command-dispatch envelope itself (validate → authorize → `ArgSpec` →
  handler) measured independently of HTTP,
- cache-aside hit/miss behaviour per storage backend (`ICacheStore` +
  `IMetadataRepository`),
- the analytics enqueue path (`RedirectAnalyticsHook` →
  `BoundedClickEventQueue::TryEnqueue` → `AnalyticsWorker`).

Worse, the three analytics "benchmarks" that already exist in `tests/perf/analytics/`
(`queue_overflow_redirect_tail_latency.cpp`,
`redirect_analytics_enabled_vs_disabled.cpp`,
`worker_batch_insert_throughput.cpp`) are **literal one-line-print placeholders**.
`tests/perf/README.md` says so explicitly ("Turning them into real measurements
is owned by the analytics milestone, not milestone 0006. Do not add real
benchmark logic here."), and
[0006 subtask 07.0/30](/docs/roadmap/0006-unified-command-model-and-tui/07.0-tests-and-conformance/30-perf-label-registration.md)
records under "Out of scope / risks": *"Making analytics perf tests meaningful:
owned by the analytics milestone, not 0006."*

**This milestone is that analytics milestone.** Closing the three analytics
placeholder TODOs is an explicit, in-scope deliverable of this milestone
(Task 02.0 subtask 04), not a side effect.

Finally, every perf number today is compared against a *single static snapshot*.
`tests/perf/redirect/baseline.json` is hand-written by a human on a quiet Release
machine and never by CI (`--write-baseline` refuses when `CI=true`). There is no
way to see a **trend** - whether p99 has been creeping up over twenty commits, or
whether a single commit caused a step change. This milestone generalises the
single-snapshot model into a durable **results-history / trace store** that every
perf and load benchmark writes a record to on each run, plus a trend-reporting
step that surfaces regressions across runs.

And there is a whole category of test the project has never had: **high-load
behaviour under a stream of URL creation**. How does the service behave when a
burst of concurrent `link.create` calls arrives? Where does latency degrade?
When does `BoundedClickEventQueue` start dropping on overflow? Does a configured
rate limiter engage at exactly the right threshold and never below it? This is
performance and capacity engineering against the project's *own* service in its
*own* test environment - the same framing as `docs/benchmarking.md`'s existing
`wrk`/`hey` runs against `127.0.0.1`. It is not an attack on anyone's system.

### Why this milestone is (effectively) independent

This milestone only *reads* code that already exists: the redirect fast path and
analytics pipeline on `master`, and the unified command model from the completed
Milestone 0006 (the redirect guard already constructs a full `CommandRegistry`,
a documented service set and an idle `JobRunner` in-process, so the command-layer
headers this milestone benchmarks are already present and compiling in the tree).
It adds no product behaviour, no new command, no new storage port. It can be
scheduled at any time. The only soft assumption is that 0006's command model is
present for the command-dispatch and `link.create` benchmarks (Task 02.0) - which
it is - so there is no hard blocker on any other milestone.

## Architecture

| Area | Decision |
|---|---|
| Measurement harness style | In-process, standalone `main()` programs driving the **real** `Router` / `CommandRegistry` / storage adapters directly, exactly like `redirect_fast_path_guard.cpp`. Deterministic, CI-friendly, no socket. |
| Latency benchmarks label | Reuse the existing `perf` CTest label. |
| High-load / stream benchmarks label | A **new** `load` CTest label, kept out of the default `-L "unit\|contract\|integration\|e2e"` union exactly as `perf` is, and out of the `perf` label too (so a routine `-L perf` run stays short). |
| Build type | Release-only. Debug builds print `skipped: not an optimized build` and exit 0, identical to the redirect guard. |
| Measurement properties | `RUN_SERIAL TRUE` + a generous `TIMEOUT` on every perf/load target (`load` gets a larger timeout than `perf`). |
| Results-history / trace store | Append-only **JSON-lines** history as the canonical sink (committed-or-published as a CI artifact), with an **optional** internal SQLite sink for richer local querying. See [00-decision-record.md](/docs/roadmap/0008-performance-and-load-testing/00-decision-record.md) §1. |
| Store boundary | The results store is **outside the command model entirely** - never reachable through `CommandRegistry`, never added to the `db.*` table allowlist (`links`, `click_events`, `jobs`). It is test/ops tooling, written directly by the harness. See SC1. |
| Shared recorder | A single `PerfRecorder` helper (new, under `tests/perf/support/`) that every perf and load benchmark links against to build and append a record. |
| External load generation | Documented `wrk`/`hey` scripts under `scripts/` / `tools/`, run manually against `127.0.0.1`, reusing `docs/benchmarking.md` methodology. Not a CTest target. |
| Trend reporting | A small tool/script under `tools/` that reads the JSON-lines history and renders a regression/trend markdown table for a CI job summary, following the redirect guard's existing table-publish pattern. |
| CI posture | Non-blocking by default (`.github/workflows/perf-analytics.yml` runs `ctest -L perf \|\| true` nightly, `continue-on-error: true`). A `load` run is added advisory-first; promoting any check to a hard gate is a separate, reviewed decision via `URLSHORTENER_PERF_GATE=1`. |
| Delegation | `app-architect` (this milestone) specifies only. `cpp-expert` implements all C++/CMake. `testing-expert` authors and reviews test coverage. |

The whole harness family lives under `tests/perf/` (latency) and a new
`tests/load/` (high-load stream), plus shared support under `tests/perf/support/`.
No product source file under `src/` or `include/` changes: this milestone measures
existing behaviour, it does not alter it.

## Tasks

| Task | Name | Category | Output |
|------|------|----------|--------|
| [01.0](/docs/roadmap/0008-performance-and-load-testing/01.0-results-history-trace-store/README.md) | Results-history / trace store | Foundation | A durable append-only results store (JSON-lines canonical + optional SQLite) and a shared `PerfRecorder` helper every benchmark writes through |
| [02.0](/docs/roadmap/0008-performance-and-load-testing/02.0-low-latency-benchmark-coverage/README.md) | Low-latency benchmark coverage | Coverage | Real benchmarks for link-creation, command-dispatch overhead, cache-aside hit/miss per backend, and the three analytics placeholders - all writing through the Task 01.0 recorder |
| [03.0](/docs/roadmap/0008-performance-and-load-testing/03.0-high-load-stream-create-tests/README.md) | High-load / stream-of-URL-creation tests | Capacity | In-process sustained + bursty concurrent create load, queue-overflow-under-load, rate-limiter-under-load, plus a documented external `wrk`/`hey` script |
| [04.0](/docs/roadmap/0008-performance-and-load-testing/04.0-trend-reporting-and-ci-wiring/README.md) | Trend reporting and CI wiring | Tooling / CI | A trend/regression reporting tool over the history store, `load` label + `sources.cmake` wiring spec, and advisory-first nightly workflow updates with a documented gate-promotion path |
| [05.0](/docs/roadmap/0008-performance-and-load-testing/05.0-tests-docs-and-rollout/README.md) | Tests, docs, and rollout | Quality | Updated `docs/testing/README.md` §3.5, `tests/perf/README.md`, and `docs/benchmarking.md`; final acceptance pass |

## Shared contracts (authoritative)

Cross-cutting rules every task must honour. A subtask that conflicts with one of
these is wrong; fix the subtask.

### SC1. The results-history store is outside the command model

The results-history / trace store (JSON-lines file and the optional internal
SQLite sink) is **test/ops tooling, not product data**. It is built and read by
harness and tooling code only. It must **never**:

- be reachable through `CommandRegistry::execute` or any command descriptor;
- be added to the `db.*` table allowlist (which is exactly `links`,
  `click_events`, `jobs` per `CLAUDE.md`) - a perf-results table is not one of
  those three and must not be exposed through `db.*`;
- share a schema, file, or connection with the production `links` /
  `click_events` / `jobs` store.

The optional SQLite sink is its **own** database file written directly via
`sqlite3`/SOCI by the harness, never routed through any port that feeds the
command layer. If this rule and any convenience ever conflict, this rule wins.

### SC2. Release-only measurement

Every perf and load benchmark measures only in an optimised build. A build
without `NDEBUG` prints exactly `skipped: not an optimized build` and exits 0,
identical to `redirect_fast_path_guard.cpp`. Debug numbers are never recorded to
the history store (a Debug record would poison trend comparisons). Record and
compare **only** in Release.

### SC3. Advisory by default; labels, serialisation, timeouts

- Latency benchmarks carry the existing **`perf`** CTest label.
- High-load / stream benchmarks carry a **new `load`** CTest label.
- Both labels are excluded from the documented default union
  `-L "unit\|contract\|integration\|e2e"`; `load` is also excluded from `perf`,
  so `-L perf` stays short. Select each explicitly (`-L perf`, `-L load`).
- Every perf/load target sets `RUN_SERIAL TRUE` (no concurrent test skews
  timing) and a `TIMEOUT` (`perf` keeps `300`; `load` gets a larger value, e.g.
  `600`, justified in its subtask).
- Runs are advisory: a regression prints and exits 0 unless
  `URLSHORTENER_PERF_GATE=1` promotes a specific, named check to a gate. Never
  silently relax a threshold to make a run pass (see SC8).

### SC4. Results record schema (minimum fields)

Every record written to the history store carries at least:

| Field | Meaning |
|---|---|
| `recorded_at` | Run timestamp (ISO-8601 UTC). |
| `git_commit` / `git_branch` | Commit SHA and branch the binary was built from. |
| `build_type` | Must be `Release`; a non-Release run is skipped (SC2), not recorded. |
| `machine` / `cpu` | Host/CPU identification, free text (whatever the OS reports). |
| `hardware_class` | Stable, **declared** grouping tag (e.g. `macbook-air-i5`, `macbook-pro-i7`, `gh-actions-ubuntu-24.04`), distinct from the free-text `cpu` string - this is the key every comparison groups by. See SC11. |
| `calibration_ns` | CPU calibration figure (as the redirect guard records) for normalisation within a `hardware_class`. |
| `benchmark` | Benchmark/scenario name (stable identifier). |
| `metrics` | The measured values with **explicit units**: latency `p50`/`p95`/`p99` (ns or ms), `throughput` (ops/s), `error_rate` (fraction), `queue_drops` (count), etc., as applicable to the benchmark. |

This is a strict superset of the current `baseline.json` fields
(`recorded`, `compiler`, `cpu`, `calibration_ns`, per-scenario
`p50_ns`/`p95_ns`/`p99_ns`/`n`): Task 01.0 subtask 05 shows how the redirect
guard's single snapshot maps onto a history record without losing the existing
baseline-comparison semantics; subtask 01 also adds the `hardware_class` field,
which `baseline.json`'s current shape does not carry (see SC11).

### SC5. Methodology (follows `docs/benchmarking.md`)

Every real benchmark follows the project methodology: a warm-up phase, **at
least 3 measured runs**, report the **median and variance**, use an **identical
dataset/config across runs**, and keep the measurement non-blocking (SC3). A run
whose relative spread exceeds the harness's reliability threshold is marked
`UNRELIABLE` and suppresses its own gate checks (noise, not a regression) - the
same rule the redirect guard already applies. `docs/benchmarking.md` grows a
"historical trace" section in Task 05.0.

### SC6. `sources.cmake` registration and target naming

No new source file is built unless it is listed in `sources.cmake`. Latency
benchmarks go in the existing `PERF_SOURCES` list; high-load benchmarks go in a
new `LOAD_SOURCES` list registered with the same `register_labeled_cpp_tests`
pattern (`register_labeled_cpp_tests(LOAD_SOURCES "load")`) plus the serial/
timeout loop. Targets follow the repo-wide `<parent_dir>__<stem>` rule
(e.g. `load__sustained_create_throughput`, `perf__...`). The shared recorder is
a support library, not a test target. This milestone **specifies** these CMake
changes; `cpp-expert` makes them (see SC9) - no `.cmake`/`CMakeLists.txt` edit is
performed by `app-architect`.

### SC7. No secrets or PII in records, logs, or the store

The history store, any benchmark stdout, and the trend report must never contain
secrets or PII: no analytics salt (`URL_SHORTENER_ANALYTICS_HASH_SALT`), no DSN
passwords, no tokens, no raw client identifiers, no raw IPs. Reuse
`observability::redactSecretValue` conventions for any config echoed into a
record's environment/notes field. Machine/CPU identification (SC4) is coarse
hardware class, not a hostname that leaks an operator's identity where that would
be sensitive. Benchmarks that seed data use synthetic targets only.

### SC8. CI stays non-blocking; gate promotion is explicit and reviewed

The nightly workflow stays `continue-on-error: true` and runs perf/load with
`|| true`. `URLSHORTENER_PERF_GATE` stays unset on the advisory job. Promoting
any specific check (a baseline p99 ceiling, a load error-rate ceiling) to a hard
gate is a separate, reviewed change that sets `URLSHORTENER_PERF_GATE=1` on a
dedicated job and names the exact check being gated. Lowering a threshold to make
a failing run pass is never done without an explicit, reviewed justification
recorded in the baseline file / history.

### SC9. In-process load is deterministic and CI-safe; external load is the project's own service

The CI-facing high-load tests drive the **real** `Router` / `CommandRegistry`
in-process (no socket, no external process), so they are deterministic and run on
any CI runner. The socket-level `wrk`/`hey` scripts are **manual**, run against
`127.0.0.1` - the project's own service in its own environment - and are framed
as capacity engineering, consistent with `docs/benchmarking.md`'s existing
tooling examples. They are not CTest targets and never point at a third-party
host.

### SC10. Delegation and ownership

`app-architect` (this milestone) produces specifications only - no C++, no CMake,
no CI YAML. `cpp-expert` implements every `.cpp`/`.hpp`, every `sources.cmake` /
`CMakeLists.txt` change, and the trend tool. `testing-expert` authors and reviews
the benchmark/load test coverage and the reliability thresholds. Each subtask's
"Constraints" restates which agent owns the work, matching the tone of
[0004 subtask 02](/docs/roadmap/0004-web-ui/01.0-web-app-shell-static-hosting-shorten-flow/02-backend-static-hosting.md).

### SC11. Hardware-class partitioning: one gated baseline, everything else is self-relative

A MacBook Air i5, a MacBook Pro i7, and a GitHub Actions runner never produce
the same absolute numbers for the same code, and CPU-calibration normalisation
(SC4's `calibration_ns`) narrows that gap but does not close it - redirect and
create-link latency are not purely ALU-bound, so two machines with the same
calibration figure can still disagree on real latency ratios. The rule:

- **Numbers are only ever compared within the same `hardware_class`.** The
  trend tool (Task 04.0/01) groups every comparison by `benchmark` +
  `build_type` + `hardware_class`; it never trends a MacBook Air run against a
  MacBook Pro run or against CI, and never trends across classes at all.
- **`hardware_class` is a declared tag, not an auto-detected guess.** It is
  read from an environment variable (e.g. `URLSHORTENER_PERF_HARDWARE_CLASS`)
  that the operator or the CI workflow sets explicitly. When unset, run-metadata
  capture (Task 01.0/01) falls back to a best-effort, visibly-marked
  auto-derived string (e.g. `auto:<cpu string>`) so a run is never dropped for
  lacking the tag - but an auto-derived class is never eligible for baseline
  comparison or a gate, only an explicitly declared one is.
- **Exactly one declared `hardware_class` carries the committed baseline and
  may ever be gated.** The nightly CI runner's class is that one class (the
  workflow sets `URLSHORTENER_PERF_HARDWARE_CLASS` to a fixed, documented value
  - see Task 04.0/03); `tests/perf/redirect/baseline.json` and any future
  committed baseline are recorded against that class only, and
  `URLSHORTENER_PERF_GATE=1` only ever compares a run against its own class's
  committed baseline.
- **A developer's laptop run is self-relative local signal, never a gate
  input.** It is recorded into the same history store under its own declared
  class (so a developer can track their own machine's trend across their own
  commits) but has no authority to fail CI and is never compared against
  another class's numbers or baseline.

This generalises the existing calibration-normalisation idea - compare ratios,
not raw numbers - one level up: compare ratios *within* a hardware class over
time, and never compare *across* classes at all.

## Dependency graph

```text
01.0 Results-history / trace store   *FOUNDATION*
   (schema, JSON-lines writer, optional SQLite sink,
    shared PerfRecorder, redirect-baseline migration)
        |
        +-----------------------+
        v                       v
02.0 Low-latency           03.0 High-load / stream
   benchmark coverage         create tests
   (link.create, dispatch,    (sustained + bursty load,
    cache-aside, analytics     queue overflow, rate
    placeholders)              limiter, wrk/hey script)
        |                       |
        +-----------+-----------+
                    v
        04.0 Trend reporting and CI wiring
        (trend/regression tool over the store,
         load label + sources.cmake spec,
         advisory-first nightly workflow)
                    |
                    v
        05.0 Tests, docs, and rollout
        (docs/testing 3.5, tests/perf/README,
         docs/benchmarking.md, acceptance pass)
```

`01.0` is the foundation and gates everything: without the recorder there is
nowhere for the new benchmarks to write. `02.0` and `03.0` both consume the
recorder and are independent of each other (one adds latency coverage, the other
adds load coverage). `04.0` needs records from `02.0`/`03.0` to have something to
trend, and wires the `load` label and the workflow. `05.0` reconciles the three
docs and runs the final acceptance pass.

The first useful deliverable is `01.0` plus `02.0` subtask 04: the three
analytics placeholders become real measurements writing to the history store -
the specific TODO this milestone inherits from 0006.

## File map

```text
tests/perf/
  support/
    perf_recorder.hpp                    # PerfRecorder: build + append a record (Task 01.0/04)
    perf_recorder.cpp
    perf_record.hpp                       # PerfRecord schema struct + field contract (Task 01.0/01)
    run_metadata.hpp                      # git/build-type/machine/cpu capture (Task 01.0/01)
  history/
    perf_history.jsonl                    # append-only JSON-lines history (gitignored or CI artifact; Task 01.0/02)
  redirect/
    redirect_fast_path_guard.cpp          # existing; migrated to also emit a PerfRecord (Task 01.0/05)
    baseline.json                         # existing committed snapshot (kept; mapped to a record)
  create/
    link_create_latency.cpp               # new: POST /link.create latency (Task 02.0/01)
  dispatch/
    command_dispatch_overhead.cpp         # new: envelope-only overhead (Task 02.0/02)
  cache/
    cache_aside_hit_miss.cpp              # new: cache-aside per backend (Task 02.0/03)
  analytics/
    queue_overflow_redirect_tail_latency.cpp   # existing placeholder -> real (Task 02.0/04)
    redirect_analytics_enabled_vs_disabled.cpp # existing placeholder -> real (Task 02.0/04)
    worker_batch_insert_throughput.cpp         # existing placeholder -> real (Task 02.0/04)

tests/load/                               # new; CTest label "load"
  support/
    load_driver.hpp                        # concurrency driver (threads, duration, burst) (Task 03.0/01)
  create/
    sustained_create_throughput.cpp        # sustained + bursty concurrent link.create (Task 03.0/01)
  analytics/
    queue_overflow_under_load.cpp          # BoundedClickEventQueue drop-on-overflow (Task 03.0/02)
  ratelimit/
    rate_limiter_under_load.cpp            # 429 at threshold, never below (Task 03.0/03)

scripts/
  load/
    wrk_create_stream.sh                   # manual external wrk/hey create-stream script (Task 03.0/04)

tools/
  perf_trend_report.py                     # reads history, renders regression/trend table (Task 04.0/01)

sources.cmake                             # PERF_SOURCES (append) + new LOAD_SOURCES list (Task 04.0/02; cpp-expert)
CMakeLists.txt                            # register_labeled_cpp_tests(LOAD_SOURCES "load") + serial/timeout (Task 04.0/02; cpp-expert)
.github/workflows/perf-analytics.yml      # add advisory load run + trend-report publish (Task 04.0/03)

docs/testing/README.md                    # §3.5 grows a "load" row (Task 05.0/01)
tests/perf/README.md                      # history store + load label + recorder (Task 05.0/01)
docs/benchmarking.md                      # "Historical trace" section (Task 05.0/02)
```

Exact file names are illustrative; `cpp-expert` may adjust stems as long as the
`<parent_dir>__<stem>` target naming and the `sources.cmake` listing stay
consistent (SC6).

## Global acceptance criteria

- [ ] A shared `PerfRecorder` exists under `tests/perf/support/`; every perf and
      load benchmark writes a record through it on each Release run.
- [ ] Each record carries at least the SC4 fields with explicit units, and a
      Debug build records nothing (prints `skipped: not an optimized build`).
- [ ] Every record carries a declared `hardware_class`; the trend tool and any
      baseline/gate comparison group strictly by `benchmark` + `build_type` +
      `hardware_class`, and only the CI-declared class ever carries a committed
      baseline or a hard gate (SC11).
- [ ] The history store is JSON-lines (canonical); the optional SQLite sink is a
      separate database file written directly by the harness, never through
      `CommandRegistry` and never added to the `db.*` allowlist (SC1).
- [ ] Link-creation, command-dispatch-overhead, and cache-aside hit/miss (per
      backend) benchmarks exist, are Release-only, and write records.
- [ ] The three analytics placeholders are real measurements writing records -
      the inherited 0006 TODO is closed and documented as closed.
- [ ] A new `load` CTest label exists, excluded from the default union and from
      `perf`; `ctest -N -L load` lists the high-load tests; each sets
      `RUN_SERIAL TRUE` and a generous `TIMEOUT`.
- [ ] The high-load suite reports a latency-degradation curve vs concurrency/
      duration, error rate, `BoundedClickEventQueue` drop behaviour under
      sustained analytics load, and correct `429` engagement at the configured
      rate-limit threshold without blocking below it.
- [ ] A documented external `wrk`/`hey` create-stream script exists under
      `scripts/`, runs against `127.0.0.1`, follows `docs/benchmarking.md`
      methodology, and is not a CTest target.
- [ ] A trend-reporting tool reads the history store and renders a regression/
      trend table suitable for a CI job summary.
- [ ] The nightly workflow runs the `load` suite advisory-first (`|| true`,
      `continue-on-error: true`, `URLSHORTENER_PERF_GATE` unset) and publishes
      the trend table; the gate-promotion path is documented, not enabled.
- [ ] No secret, salt, DSN password, token, raw client id, or raw IP appears in
      any record, benchmark output, or trend report (SC7).
- [ ] `docs/testing/README.md` §3.5, `tests/perf/README.md`, and
      `docs/benchmarking.md` describe the history store, the `load` label, the
      recorder, and the historical-trace methodology.
- [ ] No product source under `src/`/`include/` is modified by this milestone.
