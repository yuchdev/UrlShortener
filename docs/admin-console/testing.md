# Testing

This document describes the test strategy for the admin console and how to run
each suite locally. The CI workflow is `.github/workflows/admin-console.yml`.

## Backend tests

Backend tests follow the `register_labeled_cpp_tests` naming convention
(`<parent_dir>__<filename_stem>`). The CTest **labels** are only `unit`,
`contract`, `integration`, `e2e`, `conformance` and `perf`; there is no
`admin`, `fingerprint` or `tracking` label, so select those tests by **name**
with `-R`. Build first (`cmake --build cmake-build`), then run from the repo
root:

```bash
export PATH=/opt/local/bin:$PATH   # macOS/MacPorts: ensure the right cmake is on PATH

# All admin + fingerprint + tracking unit, contract and integration tests
ctest --test-dir cmake-build -R "^(admin|fingerprint|tracking)__" --output-on-failure

# One test by exact name
ctest --test-dir cmake-build -R "^admin__47_tracking_worker_rate_bound_test$" --output-on-failure

# Contract suites (all of them, the admin ones included)
ctest --test-dir cmake-build -L contract --output-on-failure

# Full backend regression
ctest --test-dir cmake-build -L "unit|contract|integration|e2e|conformance" \
  --output-on-failure
```

### CTest name prefixes

The prefix is the test's parent directory, so `tests/unit/admin/`,
`tests/integration/admin/` and `tests/contract/admin/` all produce `admin__…`
names and the numeric stems overlap between them (for example
`admin__01_admin_csrf_test` is a unit test, `admin__01_admin_auth_api_test`
an integration test and `admin__01_admin_audit_repository_contract` a
contract test). Use the full name.

| Names | Location | Coverage |
|---|---|---|
| `admin__01`-`09` (unit) | `tests/unit/admin/` | CSRF, session middleware, static assets, audit sink, first-admin CLI, transport audit, auth store, public isolation, no listener in local modes |
| `admin__10`-`19` (unit) | `tests/unit/admin/` | Page request, time range, filter parser, query translator, boundaries, hostname filter, generic list/object routes |
| `admin__20`-`30` (unit) | `tests/unit/admin/` | Analytics service and guards, overview boundaries, route registration, template/mutation/exact-method routes, hostile slug corpus, mutation budget, no N+1 on the links list |
| `admin__31`-`49` (unit) | `tests/unit/admin/` | Identity hasher, identity rate budget, visitor/fingerprint/IP commands, identity schema retention, login body decode, CSRF-denied audit user, tracking queue, ingest worker, tracking gating and hashing, string hardening, log PII scan, audit sequence index, worker rate bound, risk reasons, distinct counts |
| `admin__70`-`84` (unit) | `tests/unit/admin/` | User commands, secret args, user registry isolation, username token, last-admin concurrency, session revocation, audit list command and route, audit retention job, audit repository concurrency, masking service, privacy policy, export policy, export formatter, export job registry |
| `admin__90` (unit) | `tests/unit/admin/` | Admin I/O resume-loop backoff policy |
| `admin__01`-`30` (integration) | `tests/integration/admin/` | Auth API and flow, listener threading, URL-pair list/detail/update/concurrency/authz/SQL-injection, list rate limit, analytics overview, bind-address tests, disable stops redirect, link analytics, visitor/fingerprint/IP API, escaped-password login, tracking writes feeding reads, tracking flood vs admin login, identity DB file mode, identity analytics counts, database lock contained |
| `admin__80`-`89` (integration) | `tests/integration/admin/` | Export API, read-only cannot export raw events, export audit log, result authorization, events projection, store contention, settings secret scan, transport isolation, rate budget, analytics parity |
| `fingerprint__01`-`06` | `tests/unit/fingerprint/` | Normalizer, suspicion analyzer, risk score, config flags, fixture lint, no-egress assertion |
| `tracking__01`-`06` | `tests/integration/tracking/` | Tracking API, streaming body limit, redirect isolation, rate limit, GPC/DNT drop, indistinguishable responses |

### Contract suites

`tests/contract/admin/` runs four repository suites against the in-memory and
the SQL (SQLite) adapters:

| Test | Suite |
|---|---|
| `admin__01_admin_audit_repository_contract` | `IAdminAuditRepository` |
| `admin__02_admin_analytics_repository_contract` | `IAdminAnalyticsRepository` |
| `admin__03_identity_repository_contract` | `IVisitorProfileRepository` / `IFingerprintRepository` / `IIpAddressRepository` |
| `admin__04_tracking_event_write_contract` | `ITrackingEventRepository` write path |

Run them specifically:

```bash
ctest --test-dir cmake-build -L contract -R "^admin__" --output-on-failure
```

### Shell end-to-end tests

Admin-related shell e2e sections (POSIX-only, under
`tests/e2e/scripts/sections/`), each run against the real binary with `curl`:

| Script | CTest name | Coverage |
|---|---|---|
| `31_admin_login_flow.sh` | `e2e_31_admin_login_flow` | First-admin CLI, login, `auth/me`, logout with bad and good CSRF token, post-logout `401`, public port serves no admin content |
| `32_admin_url_pairs_list.sh` | `e2e_32_admin_url_pairs_list` | URL-pair list envelope, one invalid request |
| `33_admin_analytics_overview.sh` | `e2e_33_admin_analytics_overview` | Analytics overview after real redirects |
| `34_admin_url_pair_management.sh` | `e2e_34_admin_url_pair_management` | URL-pair detail, disable/enable (CSRF), immutable field refusal, per-link analytics |
| `35_admin_readonly_user.sh` | `e2e_35_admin_readonly_user` | Read-only role (creates a real read-only user), last-admin guard, audit log content |
| `36_tracking_enabled.sh` | `e2e_36_tracking_enabled` | Tracking endpoints on the public port, GPC drop, worker persistence visible in the console API |
| `37_exports_privacy.sh` | `e2e_37_exports_privacy` | Export jobs (all three kinds), result authorization, Settings privacy object, audit rows |

```bash
ctest --test-dir cmake-build -R "^e2e_3[1-7]" --output-on-failure
```

### Conformance corpus

The transport-agnostic corpus in `tests/conformance/commands/` holds **no**
cases for admin commands: all of them (`auth.me`, `analytics.*`, `visitor.*`,
`fingerprint.*`, `ip.*`, `user.*`, `audit.list`, `export.*`) are registered
only in the admin runtime, not in the runtime the conformance transports
build. The one admin-related corpus content is the `privacy` object of the
shared `system.info` command (`22_system.json`).
`admin__72_user_registry_isolation_test` pins the isolation of `user.*`.

## Frontend tests

Frontend tests are decoupled from CMake/CTest and run as separate npm jobs.

### Admin console (`web/admin/`)

```bash
cd web/admin
npm run lint           # eslint .
npm run typecheck      # tsc -b --noEmit
npm test               # vitest run (1547 tests at milestone close)
npm run build          # tsc -b && vite build
npm run e2e:install    # once: playwright install chromium
npm run e2e            # playwright test (requires the backend binary)
```

The Playwright suite (286 tests at milestone close; one worker, Chromium) uses
`e2e/global-setup.ts` to start six backend instances, all on loopback:

1. **Primary backend** — admin listener only (public listener disabled);
   links seeded through `serve-stdio` into a SQLite store before the server
   starts; backs most specs.
2. **Analytics backend** — admin and public listener; receives real redirects
   during setup; backs the analytics and link specs, and every mutation of the
   suite happens here.
3. **Third backend** — admin listener only, no links, a small login budget;
   for `zz-login-throttle.spec.ts` alone.
4. **Fourth backend** — admin listener only, no links, a small identity read
   budget; for the one contract test that spends that budget.
5. **Fifth backend** — admin and public listener with tracking enabled; for
   `identity-populated.spec.ts`.
6. **Sixth backend** — admin and public listener; for `exports.spec.ts`, which
   sends it a few thousand real redirects for the over-cap case.

If the default binary is missing, a local run skips the suite; with
`URL_SHORTENER_BIN` or `CI` set the run fails instead.

Override the binary path:
```bash
URL_SHORTENER_BIN=/path/to/url_shortener npm run e2e
```

### Tracker (`web/tracker/`)

```bash
cd web/tracker
npm run lint
npm run typecheck      # tsc --noEmit
npm test               # vitest run (72 tests at milestone close)
npm run build          # tsc --noEmit && vite build -> dist/tracker.js
```

### Fixture data

Fingerprint fixture files live in `tests/fixtures/fingerprints/`. The
`fingerprint__05_fixture_lint_test` test lints all fixture files. The
test-only `FixtureFingerprintProClient`
(`tests/unit/fingerprint/support/`) loads from this directory.

## Manual checklist

`docs/test/exports-privacy-and-settings.md` is a manual checklist for paths
not covered in the browser by the automated suite (job lost on restart,
`503 busy`).

## Coverage gaps (accepted)

- Postgres was not exercised for the identity contract tests or migration 008.
- Thread-sanitizer pass over the worker and retention threads has not been run.
- A test that an opted-out request with an invalid slug answers `204` is not in
  the suite.
- The admin listener resume-loop backoff is tested as a pure policy function
  only (`admin__90_admin_io_backoff_test`), not through a failing listener.
- Login throttle and audit under SQLite lock contention are not tested end-to-end.
- Not covered in the browser (mocks and the manual checklist only): an export
  job lost on restart, and the export `503 busy` answer.
