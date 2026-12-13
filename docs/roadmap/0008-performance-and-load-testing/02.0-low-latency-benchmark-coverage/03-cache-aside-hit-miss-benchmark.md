# 03 - Cache-aside hit/miss benchmark per backend

**Parent task:** 02.0 Low-latency benchmark coverage
**State:** ⬜ Not started
**Depends on:** 01.0/04 (PerfRecorder)
**Blocks:** none

## Objective

Measure the cache-aside read path - `ICacheStore::Get` hit vs miss falling back
to `IMetadataRepository::GetByShortCode` then populating the cache - across the
storage backends, so the cost of a cache hit vs a cache miss is tracked per
backend. New benchmark handed to `cpp-expert`.

## Files to add

```text
tests/perf/cache/cache_aside_hit_miss.cpp
```

## Requirements

1. Drive the cache-aside contract described in `CLAUDE.md` (Get → on miss fall
   back to repository → populate best-effort). Measure two scenarios per backend:
   a warm **cache hit** and a **cache miss + repository hit** (populate on the
   way out), mirroring the redirect guard's `*_cache_hit` /
   `*_cache_miss_repo_hit` scenario split.
2. Cover the backends that are buildable in the standard CI configuration:
   in-memory (always), SQLite (SOCI, fetched by the build), and - **guarded** -
   Redis only when a `redis-server` is reachable (per the known-environmental
   note, Redis tests skip cleanly when the server is absent; this benchmark must
   skip the Redis dimension with a clear message, not fail, when no server is
   configured). PostgreSQL is optional/guarded likewise.
3. Each backend/scenario is a distinct, stably-named record (e.g.
   `inmemory_cache_hit`, `sqlite_cache_miss_repo_hit`) so per-backend trends are
   separable in the history store.
4. Follow SC5 (warm-up, ≥3 runs, median+variance, identical dataset), reuse
   calibration normalisation, record through the `PerfRecorder`, and
   `skip_if_not_release()`.
5. Use `ManualClock` if any TTL/expiry behaviour is exercised, so time-based
   cache behaviour is deterministic.
6. Advisory only; `UNRELIABLE` suppression on high self-spread; a skipped backend
   dimension is advisory, never a failure.

## Constraints

- In-process against the real adapters from the storage factory; no socket.
- Release-only; `perf` label; `RUN_SERIAL`; `TIMEOUT 300`.
- A backend whose dependency is unavailable (Redis/Postgres) is **skipped with a
  clear message**, never a hard failure, consistent with the project's
  environmental-skip convention.
- No secrets/PII (SC7); no DSN/connection string is logged (reuse
  `redactSecretValue` conventions if a config is echoed).
- `cpp-expert` implements; `testing-expert` reviews backend coverage;
  `app-architect` specifies.

## Success criteria

- [ ] `cache__cache_aside_hit_miss` measures cache-hit and cache-miss+repo-hit
      for in-memory and SQLite, and (guarded) Redis/Postgres when available.
- [ ] Each backend/scenario records a distinctly-named p50/p95/p99 set through
      the `PerfRecorder`.
- [ ] An unavailable backend dimension skips with a clear message, not a failure.
- [ ] Debug skips; advisory on regression; unreliable runs marked.
- [ ] No DSN/connection string or other secret is logged.
