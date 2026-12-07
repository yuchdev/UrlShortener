# Milestone 0002 - Admin Console - Status

Tracks progress against [plan.md](/docs/roadmap/0002-admin_console/plan.md).

## Current status

| Task | Name | Status | Tests |
|------|------|--------|-------|
| 01.0 | React Admin Shell and Safe Login Integration | ✅ Complete (5/5 subtasks) | `admin__01`-`09` unit, `admin__01`-`03` integration, `admin__01` contract, `e2e_31_admin_login_flow`, `conformance_32` (extended); frontend 77 Vitest at task close + 30 Playwright |
| 02.0 | Admin API Query Foundation | ✅ Complete (4/4 subtasks) | `admin__10`-`18` unit, `admin__04`-`10` integration, `e2e_32_admin_url_pairs_list`; frontend 511 Vitest + 63 Playwright (cumulative) |
| 03.0 | Analytics Dashboard | ✅ Complete (3/3 subtasks) | `admin__19`-`23` unit, `admin__11`-`15` integration, `admin__02` contract, `cli__13`, `e2e_33_admin_analytics_overview`; frontend 719 Vitest + 105 Playwright (cumulative) |
| 04.0 | URL Pair List and URL Pair Analytics | ✅ Complete (4/4 subtasks) | `admin__24`-`30` unit, `admin__16`-`22` integration, `app__61`, `e2e_34_admin_url_pair_management`; frontend 1017 Vitest + 155 Playwright (cumulative) |
| 05.0 | Visitor, Fingerprint, and IP Explorer | ✅ Complete (5/5 subtasks) | `admin__31`-`34`, `37`, `38` unit, `admin__23`, `25` integration, `admin__03` contract, `e2e_35_admin_readonly_user` (identity section); frontend 1432 Vitest + 242 Playwright (cumulative) |
| 06.0 | Fingerprint Provider and Suspicion Analyzer | ✅ Complete (6/6 subtasks) | `fingerprint__01`-`06`, `admin__39`-`49` unit, `admin__26`-`30`, `tracking__01`-`06` integration, `admin__04` contract, `e2e_36_tracking_enabled`; frontend 1442 Vitest + 262 Playwright (cumulative); tracker 72 Vitest |
| 07.0 | Console Users and Audit Log | ✅ Complete (5/5 subtasks) | `admin__35`, `36`, `70`-`79` unit, `admin__24` integration, `admin__01` contract (extended), `cli__14`, `e2e_35_admin_readonly_user`; frontend 1432 Vitest + 242 Playwright (cumulative) |
| 08.0 | Exports, Privacy, and Permissions | ✅ Complete (4/4 subtasks) | `admin__80`-`84` unit, `admin__80`-`89` integration, `e2e_37_exports_privacy`; frontend 1502 Vitest + 283 Playwright (cumulative); backend 612/612 |
| 09.0 | Tests, CI, and Documentation | ✅ Complete (3/3 subtasks) | `admin__90`, `91` unit, cases added to `admin__06`, `30`, `81`-`84`, `tracking__05`; console route-coverage test; frontend 1547 Vitest + 286 Playwright (cumulative); tracker 72 Vitest; backend 614/614 |

**Legend:** ✅ Complete · 🔶 In progress / partial · ⬜ Not started

**Current gate status (2026-12-06): milestone complete, all exit gates
passed.** Backend regression
`ctest -L "unit|contract|integration|e2e|conformance"`, serial: 614/614.
Console: lint, typecheck, build, 1547 Vitest, 286 Playwright against the
freshly built server. Tracker: lint, typecheck, build, 72 Vitest. Plan's 18
global acceptance criteria: none unmet (three met with a recorded
deviation). Security: close reviews for tasks 01.0-08.0 and the 09.0
hardening review, all PASS. Thread sanitizer over the worker and retention
tests: clean after one test-fixture fix. Documentation link check: clean.
Not proven: `.github/workflows/admin-console.yml` has never run, and
Postgres was not exercised for the admin schema. Nothing is committed; the
work is uncommitted on branch `milestone/0006-unified-command-model-and-tui`.
Stack as built: React + TypeScript + Vite + TanStack Router/Query/Table +
Apache ECharts + Tailwind CSS; ThumbmarkJS as the local provider, Fingerprint
Pro from fixtures only.

- **MVP non-goals (first milestone):** public self-registration, full visual
  design polish, complex RBAC editor UI, real-time streaming dashboards,
  deleting analytics data from the UI, exposing raw fingerprint components to
  normal users. See [plan.md - Shared contracts C8](/docs/roadmap/0002-admin_console/plan.md).
- **Document map (supporting specs, kept at milestone root, untouched by this
  restructuring):**
  - 00-decision-record.md (`docs/roadmap/0002-admin_console/00-decision-record.md`, planned, not yet written) - stack + fingerprinting + auth + naming decisions
  - 01-product-and-ux-spec.md (`docs/roadmap/0002-admin_console/01-product-and-ux-spec.md`, planned, not yet written) - navigation, pages, filters, empty/error states
  - 02-react-frontend-architecture.md (`docs/roadmap/0002-admin_console/02-react-frontend-architecture.md`, planned, not yet written) - directory layout, routes, API client, React Query, tables, charts
  - 03-fingerprint-and-suspicion-model.md (`docs/roadmap/0002-admin_console/03-fingerprint-and-suspicion-model.md`, planned, not yet written) - provider strategy, envelope schema, suspicion rules, risk scoring
  - 04-admin-api-contract.md (`docs/roadmap/0002-admin_console/04-admin-api-contract.md`, planned, not yet written) - full endpoint list and response/error shapes
  - 05-data-model-and-storage.md (`docs/roadmap/0002-admin_console/05-data-model-and-storage.md`, planned, not yet written) - redirect event, fingerprint, IP, visitor profile schemas, indexes, retention
  - 06-security-privacy-permissions.md (`docs/roadmap/0002-admin_console/06-security-privacy-permissions.md`, planned, not yet written) - roles, permissions, IP/fingerprint masking, audit log, CSRF

- **2026-12-06 - Task 09.0 as built, hardening pass and corrections.**
  - *Hardening* (review:
    `docs/security/0002-09.0-hardening-review.md`, PASS). Closed the items
    carried from tasks 06.0-08.0: the admin `503` on the exception path and
    the pre-dispatch `413`/`414` now carry the standard admin response
    headers; the admin accept/resume loop backs off (10 ms doubling to 1 s,
    reset after 5 s quiet); a login attempted while the throttle store
    cannot be read answers a fixed `503 busy` before any credential check;
    the admin listener enforces the body limit while reading (it used to
    buffer the whole body first); the route metadata now lists the export
    and settings routes (`admin__91`); the `--admin-bind-address` help text
    was wrong and is corrected.
  - *Correction to an earlier fix of mine.* The recurring Vitest failure in
    `AuditLogPage.test.tsx` ("a 401 purges both as well") was patched at
    task 06.0 with a longer wait. That hid a real console defect: a query
    could re-register its cache entry after the sign-out purge, so cached
    data outlived the session. Fixed in `AuthProvider.tsx` (the cache is
    purged again when the status becomes anonymous); 30/30 under CPU load.
  - *Documentation.* `docs/admin-console/` (8 files) was written and then
    fact-checked line by line against the code; about 95 claims were
    corrected (nonexistent flags, a nonexistent dev proxy, wrong routes,
    `ctest -L` selections that match nothing). The fact-check also found
    the three code gaps listed under hardening.
  - *Spec assumption that did not hold.* The subtask 03 spec expected the
    admin commands to appear in the generated command catalog. They are
    registered only in the admin listener's own registry, so the generated
    block does not list them; `docs/commands/README.md` section 3.6 says so
    and points to `docs/admin-console/admin-api.md`.
  - *Build and CI.* `.gitignore` gained `!web/tracker/build/`: the root
    `build/` rule was hiding the tracker's build plugin from git. The
    console `e2e` script now fails instead of skipping when `CI` or
    `URL_SHORTENER_BIN` is set and the binary is missing.
    `.github/workflows/admin-console.yml` is new and **has never run**; it
    has no Postgres service, no per-job path filter, and uploads no
    Playwright traces.
  - *Thread sanitizer.* Run once on 2026-12-06 in a separate build tree over eleven tests
  (`admin__27`, `30`, `34`, `40`, `78`, `tracking__01`-`06`): no race in the
  tracking worker, the retention jobs or the admin listener. One race was
  reported in a test fixture (`tracking__02` called `HttpServer::stop()`
  from the test thread while the I/O thread was accepting); the fixture
  now joins the I/O thread first, 5/5 clean. The server binary calls
  `stop()` on its single I/O thread, so it is unaffected. The rest of the
  suite was not run under the sanitizer.
  - *Residuals accepted at close.* Export ownership is keyed on the
    username, so a recreated user of the same name can read that name's
    retained jobs (at most 256, in memory, lost on restart). An export that
    is never read has its request audit row only. A failed login's audit
    row may be dropped under database-lock contention (the login is still
    refused). A wrong content type is reported before a wrong method.
    Campaign padding cannot be removed through the form. The login throttle
    is keyed per peer, so on loopback one local user can lock out the
    others for the window. Counts are exact with no minimum-cohort floor.
    `db.rows jobs` shows retained export results to a local operator.
    Postgres was not exercised for migration 008 or the admin contract
    tests. "Job lost on restart" and the export `503 busy` are covered by
    mocked tests only.

## Decomposition tree (as built)

```text
docs/roadmap/0002-admin_console/
  plan.md
  status.md
  00-decision-record.md
  01-product-and-ux-spec.md
  02-react-frontend-architecture.md
  03-fingerprint-and-suspicion-model.md
  04-admin-api-contract.md
  05-data-model-and-storage.md
  06-security-privacy-permissions.md
  01.0-react-admin-shell-safe-login/          (5 subtasks)
    README.md
    01-frontend-app-shell.md
    02-backend-session-auth.md
    03-frontend-auth-integration.md
    04-tests-and-e2e.md
    05-audit-write-foundation-and-first-admin-cli.md   (added 2026-12-02, runs third)
  02.0-admin-api-query-foundation/             (4 subtasks)
    README.md
    01-backend-query-primitives.md
    02-frontend-query-models-and-hooks.md
    03-frontend-table-and-filter-components.md
    04-tests.md
  03.0-analytics-dashboard/                    (3 subtasks)
    README.md
    01-backend-analytics-overview.md
    02-frontend-dashboard-ui.md
    03-tests.md
  04.0-url-pair-analytics/                     (4 subtasks)
    README.md
    01-backend-url-pairs-crud.md
    02-backend-link-analytics.md
    03-frontend-url-pairs-and-link-analytics-ui.md
    04-tests.md
  05.0-visitor-fingerprint-ip-explorer/        (5 subtasks)
    README.md
    01-backend-visitor-profiles-api.md
    02-backend-fingerprints-and-ips-api.md
    03-frontend-privacy-primitives.md
    04-frontend-explorer-pages.md
    05-tests.md
  06.0-fingerprint-provider-and-suspicion-analyzer/  (6 subtasks)
    README.md
    01-backend-provider-abstraction.md
    02-backend-suspicion-analyzer.md
    03-backend-tracking-endpoints.md
    04-frontend-public-tracker.md
    05-tests-and-fixtures.md
    06-backend-tracking-write-pipeline.md
  07.0-console-users-and-audit-log/            (5 subtasks)
    README.md
    01-backend-console-users.md
    02-backend-audit-log.md
    03-frontend-console-users-ui.md
    04-frontend-audit-log-ui.md
    05-tests.md
  08.0-exports-privacy-and-permissions/        (4 subtasks)
    README.md
    01-backend-privacy-and-masking.md
    02-backend-export-service.md
    03-frontend-export-and-privacy-ui.md
    04-tests.md
  09.0-tests-ci-and-documentation/              (3 subtasks)
    README.md
    01-frontend-test-infrastructure.md
    02-backend-test-groups-and-ci.md
    03-documentation.md
```

9 task folders, 38 subtask files total. The seven `0N-*.md` supporting docs
listed above were never written and will not be (see Notes & decisions).

## Per-task detail

Tasks not listed here are `⬜ Not started`; each task folder's `README.md`
carries its own subtask table.

### Task 01.0 - React Admin Shell and Safe Login Integration (✅)

**Delivered**

- **Admin listener.** `AdminHttpServer` on its own `io_context` and thread,
  loopback only (`--admin-enabled`, `--admin-bind-address`, `--admin-port`,
  `--admin-assets-dir`, `--admin-data-dir`, session and login-throttle flags).
  The public listener serves no `/admin` route and exposes no admin command.
  Local modes (`cmd`, `tui`, `serve-stdio`, `admin-create-first-admin`) bind
  nothing.
- **Session auth.** `POST /admin/api/v1/auth/login`, `POST .../auth/logout`,
  `GET .../auth/me` over `AuthBrokerService`; cookie `admin_session`
  (HttpOnly, SameSite=Strict, Path=/admin); CSRF token
  `HMAC(URL_SHORTENER_ADMIN_CSRF_KEY, session id)` in `X-CSRF-Token`; Host
  allowlist and Origin check; idle and absolute expiry with an injected clock;
  two-dimension login throttle; decoy PBKDF2 for unknown users; security
  headers on every admin response. `auth.me` is a registry command, registered
  only in the admin runtime; roles on the wire are `admin` | `read-only`.
- **Auth store.** `<admin-data-dir>/admin_auth.db`, created `0600` in a `0700`
  directory through a versioned migration runner; symlinks, loose permissions
  and unversioned schemas are refused.
- **Audit trail.** Migration `006_admin_audit_log` (SQLite and Postgres),
  `IAdminAuditRepository` (in-memory and SQL, contract-tested), and
  `PersistentAuditSink` on the admin runtime. Recorded: every mutating
  command, `admin.create_first_admin`, `login.success`, `login.failure`,
  `login.throttled`, `logout`, `permission_denied`. Fields are sanitised and
  capped; deny and throttle rows are rate-bounded; `admin_audit_log` is
  forbidden in the `db.*` table catalog.
- **First admin.** `url_shortener admin-create-first-admin --username U
  --password-stdin --admin-data-dir DIR` (password on stdin only, atomic).
- **Frontend.** `web/admin/` (React 19, TypeScript, Vite, TanStack
  Router/Query, Tailwind): layout shell with full navigation, `apiClient`
  with the common error envelope, `AuthProvider`/`useAuth`, login page, route
  guard, `PermissionGate`, role-gated navigation. Auth state comes only from
  `auth.me`; nothing is kept in web storage.

**Tests / gate**

- Full regression `ctest -L "unit|contract|integration|e2e"`: 496/496 (unit
  342, integration 120, e2e 21, contract 13).
- Frontend: lint, typecheck, Vitest, build, and 30 Playwright tests against
  the real server binary (`npm run e2e`).
- Security: threat model
  `docs/security/0002-01.0-admin-session-threat-model.md` (T-130..T-149),
  two implementation reviews and a task-close review, final verdict PASS.
- Code review: round 1 REQUEST_CHANGES (12 findings, all fixed), round 2 LGTM.

**Reconciliation and deviations**

- Starting the server with `--admin-enabled` requires `--admin-data-dir` and
  a non-default `URL_SHORTENER_ANALYTICS_HASH_SALT`; both additions came out
  of the security reviews, not the original spec.
- Admin TLS is not built: `--admin-tls-enabled` fails as not implemented and
  any non-loopback admin bind is refused.
- No file-based SQLite migration runner exists in the repo, so the auth
  schema is applied by a versioned runner inside `AdminAuthStore` and the
  audit table is bootstrapped by its repository; the `006_*` files are the
  normative reference.
- The spec's `06_admin_no_listener_in_local_modes_test` landed as
  `admin__09_admin_no_listener_in_local_modes_test`.
- ADR 0004 §7 and plan C4 were amended to four transport-only error codes
  (`not_authenticated`, `csrf_failed`, `unsupported_media_type`,
  `rate_limited`).
- Accepted residual risks and untested paths (`RAND_bytes` failure, echo
  restore on interrupt in the first-admin CLI, read-only role in a real
  browser) are listed in the threat model's task-close review.
- Carried forward: audit retention, `audit.list`, and session revocation on
  user disable go to task 07.0; README, `CLAUDE.md` and `ARCHITECTURE.md`
  updates for the admin listener go to task 09.0.

### Task 02.0 - Admin API Query Foundation (✅)

**Delivered**

- **Query primitives** (`admin/query/`): `PageRequest`, `PageResponse`,
  `SortSpec`, `TimeRange`, `AdminFilter`, with strict parsing: decode once,
  reject NUL and control bytes, byte-length caps, at most 32 parameters,
  duplicate and unknown names refused, overflow-guarded offset capped at
  1,000,000.
- **Declarative list adapter.** `AdminCommandEndpoints::registerListRoute`
  takes an `AdminListRoute` descriptor: command, `sort_by` allowlist, accepted
  filters with their command-argument mapping (fold groups are mutually
  exclusive), optional time range. A route accepts only what it declares; the
  adapter holds no per-command logic.
- **First real route.** `GET /admin/api/v1/url-pairs` -> `link.list`
  (filters `status`, `tag`, `campaign`, `q`, `short_code`, `target_domain`;
  sort `created_at`, `slug`, `updated_at`), session-gated on the admin
  listener, absent on the public listener.
- **List rate limit.** Per-session budget on list routes
  (`--admin-list-rate-limit`, default 120; `--admin-list-rate-window-seconds`,
  default 60); over budget is `429 rate_limited`.
- **Frontend foundation** (`web/admin/src/`): URL-synced state hooks
  (`useSearchParamsState`, `usePagination`, `useFilters`, `useDateRange`),
  generic `usePagedQuery` / `useTimeRangeQuery`, models for pagination,
  filters and time range, `PaginatedTable`, `GlobalFilterBar`,
  `DateRangePicker`, and a minimal URL-pairs list page as the first consumer.
  The top-bar range and timezone selectors are URL state.

**Tests / gate**

- Full regression `ctest -L "unit|contract|integration|e2e"`: 513/513 (unit
  351, integration 127, e2e 22, contract 13).
- Frontend: lint, typecheck, build, 511 Vitest, 63 Playwright against the
  real server (links seeded through `serve-stdio` into a temporary SQLite
  store).
- Security: `docs/security/0002-02.0-admin-query-foundation-review.md`,
  verdict PASS (no SQL-injection surface; filters and sort never reach SQL
  text).
- Code review: round 1 REQUEST_CHANGES (4 blockers, all fixed), round 2 LGTM.

**Reconciliation and deviations**

- Wire format ruled during the task and written into plan C3: `page` /
  `page_size` / `sort_by` + `sort_direction`; response
  `{items,total,page,page_size}`; `from`/`to` in UTC epoch seconds;
  `timezone` validated but bucketing stays UTC.
- Stricter than the spec: unknown, duplicate or undeclared parameters are
  `400 invalid_request`; `page_size` above 500 is served as 500;
  `target_domain` / `referrer_domain` must be hostnames.
- `AdminCommandBridge`, `AdminQueryError` and `PaginationDto` from the
  original spec do not exist (superseded by ADR 0004); the adapter was
  reshaped once during review into the per-route descriptor (ADR 0004 §7
  amended).
- TanStack Virtual was not added (pages are capped at 500 rows and real
  table semantics are kept).
- **Known limitations (accepted).** `link.list` (milestone 0006,
  `src/storage/list_links_eval.cpp`) reads up to 100,000 rows and filters,
  sorts and pages in memory on every request; the per-session rate limit
  bounds the cost, SQL pushdown is not done. The SQLite links store is not in
  WAL mode, so a long admin read can delay a concurrent public link creation
  by up to the busy timeout (2.5 s by default); redirects are unaffected.
- Carried forward to task 03.0's backend subtask: the adapter covers list
  routes only - single-object routes with a time range (`analytics.overview`),
  path parameters and mutations are added by the tasks that need them;
  registration-time validation of descriptors; `Retry-After` on `429`.
- Not covered against the real server until task 07.0: the read-only
  permission path for `status=all|deleted`.

### Task 03.0 - Analytics Dashboard (✅)

**Delivered**

- **`analytics.overview`** registry command (read permission, admin runtime
  only) over `AdminAnalyticsService` and the new port
  `IAdminAnalyticsRepository` (in-memory and SQL adapters, contract-tested).
  Result: `range{from,to,bucket}`, eleven `totals`, `series{redirects,
  suspicious}` and `tracking{available}`. Redirect totals, the redirect series
  and `active_url_pairs` are real; the seven tracking-fed totals and the
  suspicious series are structurally present and zero until tasks 05.0/06.0,
  and `tracking.available` says so explicitly.
- **Single-object routes.** `AdminCommandEndpoints::registerObjectRoute`
  (`AdminObjectRoute` descriptor) alongside list routes; route descriptors are
  validated at startup; every admin `429` carries `Retry-After`; the
  per-session read-rate limit covers list and object routes.
  `GET /admin/api/v1/analytics/overview` is the first object route.
- **Dashboard and analytics overview pages** (`web/admin/`): `MetricCard`,
  `TimeSeriesChart`, `TopListCard`, `ChartFrame`, wired to the global range,
  bucket and timezone. Apache ECharts is tree-shaken, lazy-loaded in its own
  chunk, and renders no HTML (canvas only; tooltip and legend are React
  elements), so the strict CSP holds. Every chart has a data-table
  alternative. Tracking-fed cards read "Not collected yet" when the server
  says tracking is unavailable.
- **`--http-bind-address`** for the public listeners (default `0.0.0.0`,
  unchanged). Added so test harnesses bind `127.0.0.1`; `CLAUDE.md` states it.
- **Filter inputs.** `DebouncedInput` keeps an invalid draft visible with a
  validation message and leaves the applied filter alone.

**Tests / gate**

- Full regression `ctest -L "unit|contract|integration|e2e"`, serial: 526/526
  (unit 357, integration 132, e2e 23, contract 14).
- Frontend: lint, typecheck, build, 719 Vitest (stable over three runs), 105
  Playwright against the real server, including a CSP spec and real redirects
  through a second server instance bound to loopback.
- Security: `docs/security/0002-03.0-analytics-dashboard-review.md`, verdict
  PASS.
- Code review: round 1 REQUEST_CHANGES (5 blockers, all fixed), round 2 LGTM.

**Reconciliation and deviations**

- Result shape follows ADR 0004 §6: no top-links, top-referrers or
  status-code breakdown, so those dashboard cards read "not available yet".
  ADR §6 was amended for `tracking{available}` and the points below.
- Pinned behaviour: `from`/`to` inclusive UTC epoch seconds, at most
  4,000,000,000, span at most 366 days; default range is the last 24 hours;
  `series.redirects` is zero-filled by the server; `timezone` is validated
  and ignored (bucketing is UTC); a well-formed unknown slug returns the zero
  state with `200`.
- **Week buckets start on Thursday 00:00 UTC** (Unix-epoch grid, the existing
  aggregation behaviour).
- The console limits hourly buckets to ranges of 31 days or less (744
  points); the server allows up to 8785.
- `--http-bind-address` and the `tracking` flag were not in the task's spec;
  both came out of the task's security and code reviews.
- **Known limitations (accepted, pre-existing).** Click events live in a
  process-wide in-memory store by default: it is never trimmed, each overview
  scans all of it under the lock shared with ingest and the public stats
  endpoint (redirects are unaffected; the route is rate limited), and totals
  reset on restart unless an analytics backend is configured. About 23
  fixed-port Python integration tests failed together under `ctest -j16`; the
  cause (a fixed start-up sleep in the shared harness) was fixed in task
  04.0. The regression is still run serially.
- Carried forward: on `--http-bind-address ::` the socket's v6-only behaviour
  follows the OS default (document or set explicitly); the bind-address
  integration test sits under `tests/integration/admin/`.

### Task 04.0 - URL Pair List and URL Pair Analytics (✅)

**Delivered**

- **Path-template and mutation routes** in the declarative admin adapter: one
  `{slug}` segment (decoded once, hostile segments refused with `400` before
  any command or store access, `isValidSlug` before dispatch, exact routes
  win), uniform `405` + `Allow`, JSON-object bodies up to 16 KiB with
  duplicate keys rejected, and a separate per-session mutation budget
  (`--admin-mutation-rate-limit`, default 30;
  `--admin-mutation-rate-window-seconds`, default 60).
- **URL pair detail and update.** `GET` / `PATCH
  /admin/api/v1/url-pairs/{slug}` -> `link.get` / `link.update`. Editable:
  `enabled`, `expires_at`, `tags`, `metadata`, `campaign`. Target URL, slug
  and redirect type are immutable. A console disable makes the public
  redirect answer `410`.
- **Per-link analytics.** `analytics.links`, `analytics.link`,
  `analytics.link_timeseries`, `analytics.link_referrers`,
  `analytics.link_visitors`, `analytics.link_events` (read, admin runtime
  only) under `/admin/api/v1/analytics/links[...]`. Events are scoped by exact
  slug and return `event_id, occurred_at, status_code, domain, referrer,
  user_agent` only. Referrers are real counts from click events (bounded
  scan, `truncated` flag). Tracking-fed figures carry `tracking{available}`.
- **Console pages**: URL pair detail with a slug-naming disable confirmation
  (no optimistic state, double-submit guarded), an edit form, link analytics
  list and per-link analytics (summary, time series, referring sites, events).
  Untrusted strings render as text with hidden characters made visible.
- **Audit**: one row per mutating attempt, recording the NAMES of the fields
  supplied (never values), e.g. `{"fields":["enabled"]}`.

**Tests / gate**

- Full regression `ctest -L "unit|contract|integration|e2e|conformance"`,
  serial: 542/542 (unit 365, integration 139, e2e 24, conformance 16,
  contract 14).
- Frontend: lint, typecheck, build, 1017 Vitest (stable over three runs), 155
  Playwright against the real server.
- Security: threat model
  `docs/security/0002-04.0-url-pair-analytics-threat-model.md` (T-157..T-166)
  with its task-close review, verdict PASS-WITH-FIXES, fixes applied.
- Code review: round 1 REQUEST_CHANGES, round 2 LGTM.

**Reconciliation and deviations**

- **One command per route.** The spec's `PATCH` multiplexing onto
  `link.enable` / `link.disable` / `link.update` was overruled: `PATCH` maps
  to `link.update` only (`enabled` covers enable/disable). A console disable
  is therefore audited as `link.update` with `fields:["enabled"]`.
- **Scope addition.** The console has an edit form for tags, metadata,
  campaign and expiry; the plan promised only a disable action. Kept after
  the security review raised no objection. Delete and restore are not in the
  console.
- **Fixes to shared milestone-0006 code** (they also change the public API,
  CLI and TUI), found by testing the console against the real server:
  redirect statistics no longer inflate on every update and list rows now
  include live redirects (write-behind overlay in `RepositoryLinkStore`); the
  link view always carries `expires_at`; `link.update` / `link.enable` /
  `link.disable` on a soft-deleted link answer `409 slug_conflict`; referrers
  are stored and returned as origins only (`scheme://host[:port]`, nothing
  else kept); control characters are stripped from stored referrer, user
  agent and domain. `docs/commands/README.md` and the conformance corpus were
  updated; ADR 0004 §8 and §11 record the rules.
- `client_id_hash` is never returned by a console route. The generic
  `db.rows` browser still shows it to a local operator (CLI/TUI).
- `analytics.links` shows lifetime redirects and last redirect;
  `analytics.link` shows range-windowed redirects. The pages label them.
- The shared Python integration harness now waits for the server's health
  endpoint instead of a fixed sleep.
- **Accepted residual risks** (threat model close review): cache
  invalidation failure on disable is untested (no fake cache seam) and
  bounded by the cache TTL; concurrent edits are last-write-wins.
- Carried forward: a test for the storage-error branch of the statistics
  re-read; stored campaign padding cannot be removed through the form; C1
  control bytes are not stripped by `StripControl`; `invalid_field` and
  `storage_failure` have no dedicated console message.

### Task 05.0 - Visitor, Fingerprint, and IP Explorer (✅)

**Delivered**

- **Identity schema.** Migration `007_admin_identity` (SQLite and Postgres):
  `visitor_profile`, `fingerprint`, `fingerprint_signal`,
  `fingerprint_regeneration_event`, `ip_address`, `tracking_event`,
  bootstrapped by `SqlIdentitySchema::Bootstrap` into the admin auth database.
  Ports `IVisitorProfileRepository`, `IFingerprintRepository`,
  `IIpAddressRepository`, `ITrackingEventRepository` with in-memory and SQL
  adapters under one contract suite. The six tables are forbidden in the
  `db.*` table catalog.
- **Hashing.** `analytics::IdentityHasher`: three domain-separated keys
  derived from `URL_SHORTENER_ANALYTICS_HASH_SALT`, refusal of the default or
  empty salt, IPs coarsened (IPv4 `/24`, IPv6 `/48`, canonical text) before
  hashing.
- **Commands and routes** (Admin only, admin runtime only): `visitor.list`,
  `visitor.get`, `visitor.related`, `fingerprint.list`, `fingerprint.get`,
  `fingerprint.related`, `ip.list`, `ip.get`, `ip.related` under
  `/admin/api/v1/visitor-profiles`, `/fingerprints`, `/ips` (list, detail,
  three related lists each). Responses carry opaque 32-hex surrogate ids and
  coarse networks only; no stored hash and no full address is ever returned.
  `analytics.link_visitors` is now Admin only and returns `visitor_id`.
- **Adapter.** A second path token `{id}`; a tighter per-session identity
  budget (`--admin-identity-rate-limit`, default 30;
  `--admin-identity-rate-window-seconds`, default 60); one bounded,
  values-free audit row per identity read or refusal, with the hashed peer;
  start-up failure when a route declares a filter the parser cannot supply.
- **Retention.** `IdentityRetentionJob` (`--admin-identity-retention-days`,
  default 90, floor 7) ages out tracking events, signals and regeneration
  events; summary rows are kept.
- **Console pages**: visitor, fingerprint and IP lists and detail pages with
  lazily fetched related sections, `MaskedValue` / `RiskBadge` primitives, and
  Admin-only gating that sends no request for a read-only user.

**Tests / gate**

- Full regression `ctest -L "unit|contract|integration|e2e|conformance"`,
  serial: 566/566 (unit 384, integration 142, e2e 25, conformance 16,
  contract 15).
- Frontend: lint, typecheck, build, 1432 Vitest, 242 Playwright against the
  real server.
- Security: threat model
  `docs/security/0002-05.0-visitor-fingerprint-ip-explorer-threat-model.md`
  (T-167..T-185); close review
  `docs/security/0002-05.0-07.0-backend-close-review.md`, verdict PASS.
- Code review: round 1 REQUEST_CHANGES (no blockers), round 2 LGTM.

**Reconciliation and deviations**

- **Admin only** (user ruling): the plan's "browsable with correct masking
  per role" became "Admins browse; read-only users keep aggregate counts".
- **Empty until task 06.0.** Nothing writes identity rows yet, so against the
  real server every identity list is empty and `tracking.available` is
  false. Real-server tests cover empty states, validation, refusals, gating
  and audit rows; rendering of populated data is covered by mocked tests
  only until task 06.0.
- The identity tables live in the admin auth database, as the subtask spec
  says; the earlier ruling text said "the configured SQL store".
- `tracking.available` checks row existence only; the "tracking enabled"
  half arrives with task 06.0's flag.
- The retention job writes its summary audit row only when a pass deleted
  rows.
- The backend test files planned in the task's test spec exist under
  consolidated names: contract `admin__03`; integration `admin__23`, `25`;
  unit `admin__31`-`34`, `37`, `38`.
- Found by real-server tests and fixed: the fingerprint `provider` filter was
  accepted but not applied.
- Accepted: counts are exact (a small cohort can single out an individual);
  per-link unique counts run one bound query per link (at most 500); a
  related list for an unknown id answers `200` with an empty page; `404`
  reads are not audited; fingerprint signal values are returned as stored, so
  the allowlist and bounds are enforced by task 06.0's writer.

### Task 07.0 - Console Users and Audit Log (✅)

**Delivered**

- **Console users.** `user.list`, `user.get`, `user.create`, `user.enable`,
  `user.disable`, `user.set_role`, `user.reset_password` (Admin only, admin
  runtime only) under `/admin/api/v1/console-users`. Usernames are
  lower-case, immutable and never reusable
  (`^[a-z0-9][a-z0-9._-]{2,63}$`); passwords are 12 to 1024 bytes, passed as
  secret arguments that are redacted everywhere and wiped after hashing. The
  last active Admin cannot be disabled or demoted (checked and written in one
  transaction). Disable, a real role change and a password reset revoke the
  user's sessions.
- **Audit log.** `audit.list` (Admin only) at `GET /admin/api/v1/audit-log`:
  newest first, exact-match filters, field NAMES only, `source_present`
  instead of the source hash. Reading the log is itself audited, at most one
  row per session per window.
- **Retention** for both audit trails (`--admin-audit-retention-days`,
  default 365, floor 30), hourly, in bounded batches.
- **Console pages**: console users (create, enable/disable, role, reset
  password) and the audit log with filters and paging.
- **Read-only role, for real.** The end-to-end suite creates a read-only user
  through the console and signs in as it in a browser; the mocked read-only
  cases from tasks 01.0-05.0 were replaced.

**Tests / gate**

- Same regression and frontend gate as task 05.0 above (566/566; 1432
  Vitest; 242 Playwright).
- Security: threat model
  `docs/security/0002-07.0-console-users-and-audit-log-threat-model.md`
  (T-186..T-203); close review
  `docs/security/0002-05.0-07.0-backend-close-review.md`, verdict PASS.
- Code review: round 1 REQUEST_CHANGES (no blockers), round 2 LGTM.

**Reconciliation and deviations**

- The audit-log route is a dedicated handler, not a declarative list route
  (see the 2026-12-03 note); `sort_by` is refused.
- The read-only permission list is `analytics:read`, `url_pairs:read`,
  `settings:read`, `exports:create_aggregate`.
- A duplicate username answers `409 slug_conflict`.
- Found by real-server tests and fixed: passwords containing JSON-escaped
  characters could be set but not used to sign in; audit rows within one
  second were not in order; refusals on a valid session were audited without
  the user and, within a window, one user's refusal hid another's; a role
  change to the same role signed the user out.
- `user.*` and `audit.list` have no conformance corpus cases (admin runtime
  only); `admin__72` pins that isolation.
- Not built: step-up re-authentication for user management (residual risk).
- Known quirk: a method a path does not allow answers `415` before `405`
  when the request has no JSON content type.
- Accepted: the last-admin guard uses a SQLite-specific transaction mode.
- Carried to task 06.0: index or counter for the audit sequence number; a
  thread-sanitizer pass over the retention threads has not been run.

### Task 06.0 - Fingerprint Provider and Suspicion Analyzer (✅)

**Delivered**

- **Provider abstraction** (module `fingerprint`): `noop`, `thumbmark` and
  `fingerprint_pro` providers behind one interface; a normalizer with an
  18-name signal allowlist and fixed bounds (depth 32, 1024 tokens, 64
  signals, 128-byte values); confidence ceilings per provider. Fingerprint
  Pro runs from fixtures only: there is no outbound call
  (`fingerprint__06`), and its API key is read from
  `URL_SHORTENER_FINGERPRINT_PRO_API_KEY` only.
- **Suspicion analyzer**: 16 reason codes, score 0-100, levels at 25 / 50 /
  75 (configurable). An identity that is not verified server-side cannot
  reach `critical` without a server-observed reason.
- **Public tracking endpoints**: `POST /api/v1/tracking/fingerprint` and
  `POST /api/v1/tracking/redirect-beacon`, present only when tracking and
  the admin console are both enabled with a usable salt. They validate,
  throttle by TCP peer (60 per 60 s) and enqueue; they do no database work.
  Accepted, opted-out (GPC/DNT) and overflow-dropped requests all answer
  the same empty `204`.
- **Write pipeline**: bounded queue (512) and one worker thread writing
  batches of 32, one batch per 500 ms, into the admin auth database through
  its own connections. Unresolved slugs are dropped. Hashes are computed
  server-side; raw addresses, raw fingerprints and the salt are never
  stored or logged.
- **Identity data now real**: risk level, score and reasons, per-visitor
  counters, de-duplicated signals; dashboard identity totals and suspicious
  series; link visitors list; `tracking.available` = enabled and at least
  one row.
- **Request body limit enforced while reading**, for every route.
- **Public tracker** `web/tracker/` (ThumbmarkJS 1.13.0, pinned): honours
  GPC/DNT, uses no browser storage, sends allowlisted signals only. Built
  and tested, not deployed.
- **Console**: risk level as the headline, reasons as text, client-reported
  identity labelled as such.
- Flags: `--fingerprint-tracking-enabled`, `--fingerprint-provider`,
  `--fingerprint-risk-medium/-high/-critical`,
  `--fingerprint-tracking-rate-limit`, `-rate-window-seconds`,
  `-max-body-bytes`, `-queue-capacity`, `-batch-size`,
  `-flush-interval-ms`, `-busy-timeout-ms`.

**Tests / gate**

- Full regression `ctest -L "unit|contract|integration|e2e|conformance"`,
  serial: 596/596 (unit 401, integration 153, e2e 26, conformance 16, contract 16; label counts overlap).
- Frontend: console lint, typecheck, build, 1442 Vitest, 262 Playwright
  against the real server (24 of them on populated tracking data); tracker
  lint, typecheck, build, 72 Vitest.
- Security: threat model
  `docs/security/0002-06.0-fingerprint-tracking-threat-model.md`
  (T-204..T-218); close review
  `docs/security/0002-06.0-fingerprint-tracking-close-review.md`, round 2
  PASS.
- Code review: round 1 and round 2 REQUEST_CHANGES with no blockers (one
  should-fix each, both applied).

**Reconciliation and deviations**

- **Subtask 06 added** (write pipeline) by the 2026-12-04 spec amendment;
  the Task has six subtasks, built in the order 01, 02, 03, 06, 04, 05.
- **Tracker not deployed** (loop ruling D3, reversible): nothing serves or
  embeds the bundle. Before deploying: a serving route with a strict
  content security policy, same origin as the tracking endpoints, and a
  recorded lawful basis.
- The tracker sends no `visitor_id` and no `confidence`; the server
  resolves the profile from the fingerprint.
- **Defects found by this Task's tests in earlier Tasks' deliverables and
  fixed here**: dashboard identity totals, link visitors and per-link range
  (tasks 03.0-05.0, see the 2026-12-05 note); an admin login could be
  starved by tracking writes; an exception on the admin listener
  terminated the process.
- Analyzer inputs come from stored counters; recent-window figures and a
  second anomaly band are not computed. Scoring weights are the
  implementer's choice within the spec's thresholds.
- Test stems differ from the spec where numbers collided (see the
  2026-12-05 renumbering note). Extra tests: `admin__46`-`49`,
  `admin__29`, `admin__30`, `tracking__02`.
- Postgres was not exercised for the new contract tests or migration 008
  (no DSN in this environment).
- Multi-network behaviour (IP list paging, the many-IPs reason) is covered
  by backend tests only; the browser harness is loopback-only.
- Accepted: exact counts with no minimum-cohort floor; unverified client
  data can skew the identity graph; the tracker bundle still contains the
  library's disabled remote and storage code, to be re-audited on any
  upgrade.
- Carried to task 09.0: a thread-sanitizer pass over the worker and
  retention threads; a test that an opted-out request with an invalid slug
  answers `204`; `nosniff` on the admin `503`; backoff in the admin resume
  loop; login throttle and audit under lock contention.

### Task 08.0 - Exports, Privacy, and Permissions (✅)

**Delivered**

- **One masking path**: `admin::PrivacyPolicy` and `admin::MaskingService`
  used by every identity and event read and by every export; event rows
  carry only `event_id`, `occurred_at`, `status_code`, `domain`,
  `referrer`, `user_agent` (no hash, no address).
- **Exports as jobs**, admin runtime only: `export.analytics` (both
  roles), `export.events` (Admin only), and the reused `link.export`.
  Routes `POST /admin/api/v1/exports/analytics`, `/url-pairs`,
  `/redirect-events` answer `202` with a job id;
  `GET /admin/api/v1/exports/{id}` returns the job with the file content
  inline. No file is written on the server; a `path` argument is refused.
- **Limits**: range 366 days, 50,000 event rows, 10,000 analytics rows,
  1 MiB result; over a limit the job fails with an explicit error and no
  partial content. Export requests count against the mutation budget; two
  workers, queue of 16, `busy` beyond that; 256 jobs retained in memory.
- **Result access**: only the user who started a job, holding the
  permission it needed at read time, can read it; every other id answers
  one uniform `404`, and the refusal is audited.
- **Audit**: request, completion, failure and retrieval rows, names only,
  each carrying the job id. The completion or failure row is written
  before a result is returned.
- **CSV**: RFC 4180 quoting plus formula-injection neutralisation of every
  free-text column.
- **Settings**: `GET /admin/api/v1/settings` returns `system.info` with a
  non-secret `privacy` object (retention days, IP coarsening, provider,
  tracking on/off, masking).
- **Console**: Exports page (kind, range, format, optional link, progress,
  browser-side download), read-only Settings page, privacy notice, export
  entry points on the analytics, URL pairs and link pages.
- Also in this Task: the tracking worker's minimum 250 ms yield after a
  full batch (see the 2026-12-06 correction to the Task 06.0 record).

**Tests / gate**

- Full regression `ctest -L "unit|contract|integration|e2e|conformance"`,
  serial: 612/612.
- Frontend: console lint, typecheck, build, 1502 Vitest, 283 Playwright
  against the real server (21 in `e2e/exports.spec.ts`, on a sixth
  backend); tracker 72 Vitest.
- Shell e2e `e2e_37_exports_privacy`.
- Security: threat model
  `docs/security/0002-08.0-exports-privacy-permissions-threat-model.md`
  (T-219..T-233); close review
  `docs/security/0002-08.0-exports-privacy-permissions-close-review.md`,
  round 2 PASS. Code review LGTM.
- Manual checklist `docs/test/exports-privacy-and-settings.md`.

**Reconciliation and deviations**

- See the 2026-12-06 notes "Task 08.0 subtasks 01-03 as built, deviations
  and fixes" and "Task 08.0 close review" for the full list (page size
  500, job failure code `invalid_field`, uniform `404`, ownership by user,
  completion row written at first read).
- All four subtask specs are consumed; where the 2026-12-06 notes differ
  from the spec text, the notes describe what was built.
- Not covered in the browser (mocks and manual checklist only): a job lost
  on server restart; `503 busy`.
- Carried to task 09.0: a job never read back has only its request row; an
  out-of-memory error while building the completion row would leave that
  job answering `503`; export ownership is keyed on the username, so a
  recreated user with the same name inherits that name's retained jobs;
  `db.rows jobs` on the local operator transports can see retained
  results; `admin__85` runs against an in-memory audit store; one
  real-time case in `admin__47`; duplicated `to_epoch_seconds`/`cap`
  helpers in `masking_service.cpp` and `export_formatter.cpp`.

### Task 09.0 - Tests, CI, and Documentation (✅)

**Delivered**

- **Frontend test infrastructure**: package scripts `lint`, `typecheck`,
  `test`, `test:watch`, `build`, `e2e`, `e2e:install`; a route-coverage
  test that re-parses the C++ route files and fails when a server route
  (40 today) has no mock handler; the Playwright harness with six backend
  configurations; `e2e` fails without a binary under CI.
- **Backend test groups and CI**: `admin__`, `fingerprint__` and
  `tracking__` name prefixes; `admin__90` (accept-loop backoff),
  `admin__91` (route metadata coverage); workflow
  `.github/workflows/admin-console.yml` with frontend, tracker, backend
  build, unit, integration plus e2e sections 31-37, contract and browser
  jobs.
- **Documentation**: `docs/admin-console/` (README, admin API, React
  architecture, fingerprinting, security and privacy, local development,
  testing, screens); the admin console sections of `README.md`,
  `CLAUDE.md`, `ARCHITECTURE.md`, `docs/README.md` and
  `docs/commands/README.md`; manual checklist
  `docs/test/exports-privacy-and-settings.md`.
- **Hardening pass** over the items carried from earlier Tasks (see the
  2026-12-06 note).

**Tests / gate**

- Full regression `ctest -L "unit|contract|integration|e2e|conformance"`,
  serial: 614/614.
- Console: lint, typecheck, build, 1547 Vitest,
  286 Playwright against the freshly built server with
  `CI=true`. Tracker: lint, typecheck, build, 72 Vitest.
- Spec compliance: PASS on all three subtasks. Plan's 18 global acceptance
  criteria: none unmet; three met with a recorded deviation (identity
  explorer is Admin-only; Fingerprint Pro runs from fixtures only; the CI
  workflow has not run).
- Security: `docs/security/0002-09.0-hardening-review.md`, PASS.

**Reconciliation and deviations**

- The CI workflow is written but unproven until its first run on GitHub.
- No Postgres leg in CI and none run locally (no DSN here).
- Admin commands are documented by hand, not in the generated catalog.
- Thread sanitizer: Run once on 2026-12-06 in a separate build tree over eleven tests
  (`admin__27`, `30`, `34`, `40`, `78`, `tracking__01`-`06`): no race in the
  tracking worker, the retention jobs or the admin listener. One race was
  reported in a test fixture (`tracking__02` called `HttpServer::stop()`
  from the test thread while the I/O thread was accepting); the fixture
  now joins the I/O thread first, 5/5 clean. The server binary calls
  `stop()` on its single I/O thread, so it is unaffected. The rest of the
  suite was not run under the sanitizer.
