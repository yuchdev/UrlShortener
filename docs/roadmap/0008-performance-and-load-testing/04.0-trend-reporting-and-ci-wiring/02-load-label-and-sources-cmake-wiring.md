# 02 - `load` label and `sources.cmake` wiring

**Parent task:** 04.0 Trend reporting and CI wiring
**State:** ⬜ Not started
**Depends on:** 03.0/01 (first load test exists)
**Blocks:** 03 (nightly workflow)

## Objective

Register the new perf/load sources into the build: append the Task 02.0 latency
benchmarks to `PERF_SOURCES`, add a new `LOAD_SOURCES` list for the Task 03.0
high-load tests under a new `load` CTest label, and link the Task 01.0 support
library. This subtask **specifies** the exact CMake shape; `cpp-expert` performs
every edit (`app-architect` edits no `.cmake`/`CMakeLists.txt`, SC6/SC10).

## Files to modify (by `cpp-expert`)

```text
sources.cmake        # PERF_SOURCES (append Task 02.0 files + support lib); new LOAD_SOURCES
CMakeLists.txt       # register_labeled_cpp_tests(LOAD_SOURCES "load") + serial/timeout loop
```

## Requirements

1. **Support library.** The Task 01.0 `tests/perf/support/*.cpp`
   (`perf_record`, `run_metadata`, `jsonl_history_writer`, `sqlite_history_sink`,
   `perf_recorder`) and the Task 03.0 `tests/load/support/load_driver.cpp` are
   compiled into a small support library (or object library) that the benchmark
   executables link against - **not** test targets themselves. Specify its list
   in `sources.cmake` and its link wiring so every benchmark can call the
   recorder/driver.
2. **`PERF_SOURCES` additions.** Append the Task 02.0 files
   (`tests/perf/create/link_create_latency.cpp`,
   `tests/perf/dispatch/command_dispatch_overhead.cpp`,
   `tests/perf/cache/cache_aside_hit_miss.cpp`) to the existing `PERF_SOURCES`
   list, keeping the existing four entries. The three analytics files stay (Task
   02.0/04 only changes their bodies).
3. **New `LOAD_SOURCES` list.** Add a `LOAD_SOURCES` list holding the Task 03.0
   benchmark `.cpp`s (`tests/load/create/sustained_create_throughput.cpp`,
   `tests/load/analytics/queue_overflow_under_load.cpp`,
   `tests/load/ratelimit/rate_limiter_under_load.cpp`). The `wrk`/`hey` shell
   script is **not** listed (not a CTest target).
4. **Registration shape** (mirrors the existing `PERF_SOURCES` pattern in
   `CMakeLists.txt`):

   ```cmake
   register_labeled_cpp_tests(LOAD_SOURCES "load")
   foreach(load_src IN LISTS LOAD_SOURCES)
     get_filename_component(load_stem   ${load_src} NAME_WE)
     get_filename_component(load_dir    ${load_src} DIRECTORY)
     get_filename_component(load_parent ${load_dir} NAME)
     set_tests_properties(${load_parent}__${load_stem}
       PROPERTIES RUN_SERIAL TRUE TIMEOUT 600)
   endforeach()
   ```

   `TIMEOUT 600` (larger than `perf`'s `300`) accommodates the duration-bounded
   load windows (SC3); the exact value is `cpp-expert`'s to tune but must exceed
   `perf`'s and be justified in a comment.
5. **Label discipline.** The `load` label is kept out of the documented union
   `-L "unit|contract|integration|e2e"` **and** out of `perf`, so `-L perf` never
   pulls in the long load tests and routine developer runs never run either.
   Target names follow the `<parent_dir>__<stem>` rule (one naming scheme only).
6. Document, in `sources.cmake` comments near `LOAD_SOURCES`, the same caveats
   the `PERF_SOURCES` block carries (own `main()`, advisory, serial, kept out of
   the default union), pointing at `docs/testing/README.md` §3.5.

## Constraints

- `app-architect` writes **no** CMake; this subtask is the spec, `cpp-expert`
  makes every edit (SC6/SC10).
- Do not rename or relabel any existing test (`perf` stays `perf`).
- Never reconfigure an existing build tree to add these; a fresh configure picks
  them up (consistent with the repo's build hygiene).

## Success criteria

- [ ] The support sources compile into a library the benchmarks link; no support
      file is a CTest target.
- [ ] `PERF_SOURCES` gains the three Task 02.0 files; the existing four remain.
- [ ] `LOAD_SOURCES` exists, is registered under `load`, and every load target has
      `RUN_SERIAL TRUE` and a `TIMEOUT` larger than `perf`'s.
- [ ] `ctest -N -L load` lists the Task 03.0 tests; `ctest -N -L perf` lists the
      full perf set; neither label is in the default union.
- [ ] Target names follow `<parent_dir>__<stem>`; no existing test changes name or
      label.
