# 02 - Backend Test Groups and CI

> Amended 2026-12-02 per ADR 0004 (amend: groups `admin__`/`fingerprint__`/
> `tracking__` + `tests/contract/admin/`; backend CI adds contract jobs;
> frontend jobs decoupled; path filters match the amended plan File map).

**Parent task:** 09.0 Tests, CI, and Documentation
**State:** ✅ Complete
**Depends on:** none
**Blocks:** none

## Objective

Confirm the backend test groups from tasks 01.0–08.0 are complete and wire a CI
workflow running the decoupled frontend jobs and the backend
build/unit/integration/**contract** jobs.

## Test groups to verify exist

```text
tests/unit/admin/            (CTest prefix admin__)
tests/integration/admin/     (CTest prefix admin__)
tests/contract/admin/        (CTest prefix admin__; repository contract suites on in-memory + SQLite/Postgres)
tests/unit/fingerprint/      (CTest prefix fingerprint__)
tests/integration/tracking/  (CTest prefix tracking__)
tests/fixtures/fingerprints/ (fixture data, not a test group)
```

These are created across tasks 01.0–08.0's own test subtasks via
`register_labeled_cpp_tests` (target name `<parent_dir>__<stem>`). This subtask
audits that every file each task's spec named landed in the right group and is
listed in `sources.cmake`, not that the groups are created fresh. The admin
repository **contract** suites (`tests/contract/admin/`) run against the in-memory
and SQL adapters per ADR 0004 §13 — these are new relative to the original spec,
which assumed no contract group.

## CI file to add/extend

```text
.github/workflows/admin-console.yml
```

## CI jobs required

```text
frontend lint        (web/admin: npm run lint)
frontend typecheck   (web/admin: npm run typecheck)
frontend unit tests  (web/admin: npm run test)
frontend build       (web/admin: npm run build)
frontend e2e smoke   (web/admin: npm run e2e)
backend build
backend unit tests        (ctest -L unit,     admin__/fingerprint__ targets)
backend integration tests (ctest -L integration, admin__/tracking__ targets)
backend contract tests    (ctest -L contract, admin__ repository suites)
```

## Requirements

1. `admin-console.yml` triggers on changes under the real paths from the amended
   plan File map: `web/admin/`, `web/tracker/` (**not** `web/public-tracker/`),
   `src/admin/`, `src/fingerprint/`, `src/tracking/`,
   `include/url_shortener/admin/`, `include/url_shortener/fingerprint/`,
   `include/url_shortener/tracking/`, the new storage adapters/migrations under
   `src/storage/` + `db/migrations/postgres/`, and
   `docs/roadmap/0002-admin_console/` (or the project's existing `.github/workflows/`
   path-filter convention if one is established — check before inventing one).
2. Frontend jobs run in `web/admin/` using the five package scripts from subtask
   01 (`lint`, `typecheck`, `test`, `build`, `e2e`), fully decoupled from
   CMake/CTest (ADR 0004 §13).
3. Backend jobs build and run the project's existing CTest suite, including the
   `contract` label for the admin repository suites; scope to the
   `admin__`/`fingerprint__`/`tracking__` targets following the project's existing
   CTest-scoping convention.
4. The e2e job depends on a built frontend plus a running (or MSW-mocked) admin
   listener; document the chosen approach in the workflow comments so subtask 03's
   docs can reference it accurately.
5. Cross-check every backend test file named across tasks 01.0–08.0's test
   subtasks is present under one of the groups above and listed in `sources.cmake`;
   file a follow-up note in `status.md` if any are missing once tasks are
   implemented.

## Constraints

- Do not duplicate or replace the project's existing top-level C++ CI workflow —
  extend or add alongside it, following the `.github/workflows/` convention.
- The admin listener is loopback-only; any backend integration/e2e job that binds
  it must bind `127.0.0.1` and must never expose `/admin` on `0.0.0.0`
  (CLAUDE.md, ADR 0004 §1).

## Success criteria

- [ ] `.github/workflows/admin-console.yml` exists with all nine job categories
      (five frontend + build + unit + integration + contract).
- [ ] CI runs frontend and backend tests on every relevant PR per the path
      filters above.
- [ ] The React app builds successfully in CI.
- [ ] Admin API integration tests and admin repository contract suites run in CI.
- [ ] The e2e smoke job covers login and dashboard against the loopback listener.
