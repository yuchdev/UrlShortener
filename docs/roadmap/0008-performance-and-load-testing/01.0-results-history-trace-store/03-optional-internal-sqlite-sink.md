# 03 - Optional internal SQLite sink

**Parent task:** 01.0 Results-history / trace store
**State:** ⬜ Not started
**Depends on:** 01 (record schema)
**Blocks:** 04 (recorder)

## Objective

Implement an **optional** secondary sink that writes each `PerfRecord` into a
dedicated, internal SQLite database file for richer local querying ("last 50 runs
of benchmark X on CPU class Y"). This is purely test/ops tooling; it must stay
completely outside the command model and the `db.*` allowlist. New harness code
handed to `cpp-expert`.

## Files to add

```text
tests/perf/support/sqlite_history_sink.hpp
tests/perf/support/sqlite_history_sink.cpp
```

## Requirements

1. `SqliteHistorySink` opens its **own** database file (default
   `tests/perf/history/perf_history.sqlite`, path from a build-time define / env
   override) and lazily creates a single `perf_runs` table whose columns mirror
   the SC4 fields plus one row per metric (or a `metrics` JSON column - choose and
   document). It writes directly via `sqlite3`/SOCI in the harness process.
2. This sink is **disabled by default** and enabled only when an env var (e.g.
   `URLSHORTENER_PERF_SQLITE=1`) is set, so the JSON-lines writer (subtask 02)
   remains the always-on canonical sink and no SQLite file appears unless asked
   for.
3. **Hard boundary (SC1).** The database file, its table, and its connection:
   - are never shared with the production `links`/`click_events`/`jobs` store;
   - are never reachable through `CommandRegistry::execute` or any descriptor;
   - are never added to the `db.*` table allowlist - `perf_runs` is **not** one
     of `links`, `click_events`, `jobs` and must not be queryable through
     `db.*`. This sink links no command-layer header.
4. Best-effort and Release-only, identical to subtask 02: a SQLite open/insert
   failure degrades to a stderr note and never fails a benchmark; a non-`Release`
   record is refused.
5. The sink reuses the SOCI/SQLite dependency already fetched by the build; it
   adds no new third-party dependency.
6. No secrets/PII in any column (SC7).

## Constraints

- This is strictly additive and optional: with the env var unset, nothing about
  this subtask changes benchmark behaviour or output.
- `perf_runs` lives in its own file; do not co-locate it in any backend's
  production database, even in tests.
- `cpp-expert` implements; `app-architect` specifies; `testing-expert` reviews
  that the schema supports the trend queries Task 04.0 needs.

## Success criteria

- [ ] With `URLSHORTENER_PERF_SQLITE=1`, records land in a dedicated
      `perf_runs` table in a separate SQLite file; without it, no SQLite file is
      touched.
- [ ] The sink links no command-layer header and `perf_runs` is unreachable
      through `CommandRegistry` / `db.*` (verified by inspection and a note in the
      task; the allowlist is unchanged).
- [ ] A SQLite failure is advisory, never fatal; a non-`Release` record is
      refused.
- [ ] No new third-party dependency is introduced; no secret/PII in any column.
