# Milestone 0002 - Admin Console

## Reconciliation (2026-12-02)

This plan was authored 2026-09-21, before Milestone 0006 (unified command model,
ADR 0002/0003) landed. The as-written specs conflict with the as-built code in
every implementation Task. The four forks were ruled on 2026-12-02 (registry
commands; a separate loopback admin listener; hash-only identity data with no
redirect-path change; all nine Tasks in scope) and turned into concrete
contracts by
[**ADR 0004 - Admin Console Reconciliation**](/docs/adr/0004-admin-console-reconciliation.md).
**ADR 0004 + this plan are the authoritative design**; the seven planned
supporting spec docs will not be written. Where the prose below predates the
reconciliation, the sections marked below (Architecture, Shared contracts
C1-C8, File map, Tasks Output cells, Dependency graph, Global acceptance
criteria) have been amended to agree with ADR 0004; see
[status.md](/docs/roadmap/0002-admin_console/status.md) for the per-subtask
dispositions.

## Background

The URL shortener currently has no operator-facing surface: there is no way to
see traffic, spot abuse, or browse the URL pairs, visitor identities,
fingerprints, or IP addresses the redirect service already observes. This
milestone builds a React-based web admin console that is **analytics-first**:
tables for URL pairs, fingerprints, IPs, and visitor profiles are required,
but they stay secondary to traffic analytics, abuse detection, identity/
fingerprint exploration, and operational visibility.

The console must answer, at a glance:

```text
What links are being used?
Who or what is using them?
Where does traffic come from?
Which links/fingerprints/IPs look suspicious?
What changed recently?
```

Visitor identity is established through a dual-tier fingerprinting strategy.
Production deployments use **Fingerprint Pro / Fingerprint Identification +
Smart Signals**, selected specifically because the requirement is not merely a
stable `visitorId` but detection of **suspicious or unrealistic fingerprints**
(bot signals, tampering, anti-detect browsers, VPN/proxy/Tor, anomaly
scoring). Browser-only libraries compute their result client-side and are
weaker against spoofing, so local/dev/offline environments fall back to
ThumbmarkJS or FingerprintJS OSS behind the same `FingerprintProvider`
interface, and an internal `SuspicionAnalyzer` always re-scores every
fingerprint against provider signals plus local redirect history regardless
of which provider produced it.

Full rationale, provider comparison, and naming conventions live in
00-decision-record.md (`docs/roadmap/0002-admin_console/00-decision-record.md`, planned, not yet written).

> **Note (added with Milestone 0006; superseded by ADR 0004):** Prerequisite:
> [Milestone 0006](/docs/roadmap/0006-unified-command-model-and-tui/plan.md)
> must complete first. `/admin/api/v1/url-pairs*` is a projection of registry
> commands (`link.list`, `link.get`, `link.update`, `link.enable`,
> `link.disable`, `link.stats`; `db.rows` on `click_events` for raw event views).
> Per [ADR 0004 §6](/docs/adr/0004-admin-console-reconciliation.md), analytics,
> visitor/fingerprint/IP, console-user (`user.*`), audit (`audit.list`), export,
> and `auth.me` **are** registry commands; only `auth.login`/`auth.logout` (which
> bear the raw token secret) and the public tracking ingest handlers are
> deliberately outside the registry.

## Architecture

| Area | Decision |
|---|---|
| Frontend framework | React + TypeScript |
| Build tool | Vite |
| Routing | TanStack Router |
| Server state | TanStack Query |
| Tables | TanStack Table + TanStack Virtual |
| Charts | Apache ECharts via a thin internal wrapper |
| Forms | React Hook Form + Zod |
| Styling | Tailwind CSS + shadcn/ui-style component wrappers |
| Auth model | Dedicated **loopback admin listener** (`--admin-port`, binds `127.0.0.1`); cookie session (`admin_session`, `HttpOnly`, `SameSite=Strict`) + CSRF (`X-CSRF-Token`) over the existing `AuthBrokerService`; see [ADR 0004 §1-2](/docs/adr/0004-admin-console-reconciliation.md) |
| Backend shape | **Registry commands + services** (ADR 0002); `/admin/api/v1/*` is a thin route->command adapter (ADR 0004 §1, §6-7). No `src/admin/controllers/*` holding business logic. |
| Production fingerprint provider | Fingerprint Pro / Fingerprint Identification + Smart Signals (fixtures only this run) |
| Local/dev fallback fingerprint provider | ThumbmarkJS (single fallback; FingerprintJS OSS dropped) behind the same provider interface |
| Suspicion model | Provider smart signals + internal SuspicionAnalyzer rules |

The frontend lives under `web/admin/` (React + TypeScript + Vite + TanStack
Router/Query/Table + ECharts + Tailwind, npm), and is served as static assets by
a **dedicated loopback admin listener** under `/admin` (ADR 0004 §1). Admin
backend code lives under `src/admin/` as **services + thin route->command
adapters** (no `controllers/` holding business logic); the fingerprint-provider
and suspicion layer lives under `src/fingerprint/` and `src/tracking/`, with a
minimal public, unauthenticated tracker bundle under `web/tracker/`. The admin
command descriptors are registered into the one `CommandRegistry` built by
`composition::build_command_runtime` (contract C11). See
[ADR 0004](/docs/adr/0004-admin-console-reconciliation.md) for the full design.

## Tasks

| Task | Name | Category | Output |
|------|------|----------|--------|
| [01.0](/docs/roadmap/0002-admin_console/01.0-react-admin-shell-safe-login/README.md) | React Admin Shell and Safe Login Integration | Foundation | Usable `/admin` shell wired to the existing safe-login system |
| [02.0](/docs/roadmap/0002-admin_console/02.0-admin-api-query-foundation/README.md) | Admin API Query Foundation | Infrastructure | The loopback admin listener, session/CSRF middleware, static-asset handler, and shared query-param<->`args_builder` translation + error envelope; the thin route->command adapter pattern (ADR 0004 §1-2, §6-7). No per-command mapping layer. |
| [03.0](/docs/roadmap/0002-admin_console/03.0-analytics-dashboard/README.md) | Analytics Dashboard | Analytics | `/admin/dashboard` and `/admin/analytics/overview` backed by `analytics.overview` over `GetAggregateStats` + identity tables; buckets `hour\|day\|week` |
| [04.0](/docs/roadmap/0002-admin_console/04.0-url-pair-analytics/README.md) | URL Pair List and URL Pair Analytics | Analytics | Paginated URL pair browsing (addressed by **slug**) plus per-link analytics, backed by reused `link.list/get/update/enable/disable/stats` + new `analytics.link*` commands (ADR 0004 §6) |
| [05.0](/docs/roadmap/0002-admin_console/05.0-visitor-fingerprint-ip-explorer/README.md) | Visitor, Fingerprint, and IP Explorer | Identity | Hash-only identity tables + repositories and the `visitor.*`/`fingerprint.*`/`ip.*` read commands (coarse/masked only) |
| [06.0](/docs/roadmap/0002-admin_console/06.0-fingerprint-provider-and-suspicion-analyzer/README.md) | Fingerprint Provider and Suspicion Analyzer | Fingerprinting | `IFingerprintProvider` (Pro/Thumbmark/Noop), normalization, `SuspicionAnalyzer`, and the **public** tracking ingest handlers that write `tracking_event` (best-effort, redirect path untouched) |
| [07.0](/docs/roadmap/0002-admin_console/07.0-console-users-and-audit-log/README.md) | Console Users and Audit Log | Admin Ops | `user.*` management commands (permission `manage_users`, allowed over the admin transport only; `auth.me` is owned by Task 01.0), and the `audit.list` read over the unified `admin_audit_log`. Audit **write** infrastructure (`PersistentAuditSink` + table) moves to task 01.0. |
| [08.0](/docs/roadmap/0002-admin_console/08.0-exports-privacy-and-permissions/README.md) | Exports, Privacy, and Permissions | Privacy | `MaskingService`/`PrivacyPolicy`, the `export.analytics`/`export.events` (+ reused `link.export`) job commands, and the read-only Settings view over `system.info` |
| [09.0](/docs/roadmap/0002-admin_console/09.0-tests-ci-and-documentation/README.md) | Tests, CI, and Documentation | Quality | Full test coverage, CI wiring, and `docs/admin-console/` documentation |

## Shared contracts (authoritative)

Cross-cutting rules every task must honor. Reconciled against
[ADR 0004](/docs/adr/0004-admin-console-reconciliation.md) (2026-12-02), which is
the authoritative source; the section numbers below point into it.

### C1. Fingerprint provider abstraction boundary

All fingerprint collection goes through an `IFingerprintProvider` interface
(`FingerprintProProvider`, `ThumbmarkProvider`, `NoopFingerprintProvider`;
FingerprintJS OSS dropped). Provider-specific JSON must never leak past the
normalization boundary — every provider result is normalized into
`ClientFingerprintEnvelope` / `FingerprintSignals` by `FingerprintNormalizer`
before it reaches storage or the admin API. Fingerprint Pro verification is an
injected `IFingerprintProClient` seam with a fixture-backed fake; the real HTTP
client is off by default. See
[ADR 0004 §10](/docs/adr/0004-admin-console-reconciliation.md).

### C2. Auth/session model

The admin console is served by a **dedicated loopback admin listener**
(`--admin-port`, binds `127.0.0.1`), never the public `0.0.0.0` listener.
Sessions use the existing `AuthBrokerService` (hash-only token persistence
preserved): an `HttpOnly`, `SameSite=Strict`, `Path=/admin` cookie
`admin_session` carries the raw token (re-introspected per request); `Secure` is
set only when the admin connection is TLS. CSRF is a synchronizer token
`hex(HMAC(key, session.id))` delivered via `GET /admin/api/v1/auth/me` and
required in the `X-CSRF-Token` header on every mutating request. Idle
(`--admin-session-idle-seconds`) and absolute (`--admin-session-absolute-seconds`)
expiry apply; login is throttled; login errors are generic. The session maps to
`commands::CallerContext{principal=username, control_set=role, transport="admin"}`,
and `control_set` is the sole authorization input (contract C7 of Milestone
0006). `auth.login`/`auth.logout` are transport auth endpoints (they bear the raw
token secret); `auth.me` is a registry command. `PermissionGate` on the frontend
hides unavailable actions but is **not** a security boundary. See
[ADR 0004 §1, §2, §4](/docs/adr/0004-admin-console-reconciliation.md).

### C3. Pagination & query contract

Every list endpoint accepts `page`, `page_size`, `sort_by`, `sort_direction`
(defaults `page=1`, `page_size=50`, capped at `500`) and every analytics
endpoint additionally accepts `from`, `to`, `bucket` (`hour|day|week`, **not**
`minute`), `timezone`, with the existing 366-day range cap
(`AggregateQueryValidator`). Responses use the shared `PageResponse<T>`
envelope. All of this is built once in task 02.0 and reused by every later task.

Mapping for registry-backed (`link.*`) lists: `offset = (page - 1) * page_size`,
`limit = page_size` (`1..500`, same cap as `link.list`), `sort_by` ->
`sort` (allowed: `created_at`, `slug`, `updated_at`; other values ->
`invalid_request`), `sort_direction` -> `order`, `PageResponse.total` =
command `total`. The query<->args translation is a thin adapter (task 02.0),
not a per-command mapping layer. See
[ADR 0004 §6, §7](/docs/adr/0004-admin-console-reconciliation.md).

**Wire format (ruled 2026-12-02, binding on backend and frontend).** List
requests take `page` (1-based), `page_size` (1..500, default 50), and `sort_by`
+ `sort_direction` (`asc|desc`, both or neither; each list declares its own
`sort_by` allowlist). List responses are exactly
`{ "items": [...], "total": n, "page": n, "page_size": n }`; the transport maps
to and from the commands' `offset`/`limit`. Time ranges are `from`/`to` in UTC
epoch seconds (`to` inclusive), `bucket` in `hour|day|week`, span at most 366
days. `timezone` (an IANA name) is accepted and validated, but bucketing stays
UTC in this milestone. Filters are flat query parameters under their own names;
on link lists `short_code` and `target_domain` fold into `q`. An omitted
`status` means the command default. Each list route declares the
filters and sort fields it accepts; any other parameter - unknown, duplicated,
or a shared filter the route does not declare - is `400 invalid_request`
(never silently ignored). `page_size` above 500 is served as 500.
`target_domain` and `referrer_domain` must be hostnames (labels of
`[a-z0-9-]`, 1-63 characters, no hyphen at a label edge, 253 characters at
most) and are lower-cased. Free-text filters are limited to 128 UTF-8 bytes.
List routes are rate limited per session (`429 rate_limited`); see
[ADR 0004 §7](/docs/adr/0004-admin-console-reconciliation.md).

**Path-template and mutation routes (ruled 2026-12-02, Task 04.0; shared by
later `{id}`/write surfaces).** A path-parameter route captures a single
`{slug}`/`{id}` segment, percent-decodes it **once**, rejects an encoded
separator / NUL / control byte / dot-segment, and validates the grammar
**before** dispatch (`400 invalid_request`, never a store probe); exact routes
win over templates; each path shape has a method allowlist (`405` + `Allow` on a
wrong method). A mutation route (`PATCH`/`POST`) parses a size-capped JSON object
with the sanctioned scanner, maps body members to command args (unknown members
rejected by the command's ArgSpec, not dropped by the transport), never lets the
body override the path parameter, and counts against a **separate, smaller**
per-session mutation budget (`--admin-mutation-rate-limit`, default 30;
`--admin-mutation-rate-window-seconds`, default 60), keyed on the session id.
Authorization stays the registry's; CSRF/Content-Type/Origin stay in the session
middleware. See [ADR 0004 §7](/docs/adr/0004-admin-console-reconciliation.md).

### C4. Common API error format

Every `/admin/api/v1/*` error response reuses `makeApiErrorResponse` and the
as-built command error-code -> HTTP table (`src/commands/error_codes.cpp`):

```json
{ "error": { "code": "invalid_request", "message": "...", "request_id": "req_..." } }
```

The vocabulary is the as-built command legacy codes — notably an invalid field
is **`invalid_request`** (not `validation_error`) — plus `not_found`,
`slug_conflict`, `reserved_slug`, `invalid_url`, `invalid_slug`,
`not_authorized`, `unsupported`, `busy`, `repository`, `internal_error`, **plus
four transport-only codes** the admin transport produces before any command
runs: `not_authenticated` (`401`), `csrf_failed` (`403`),
`unsupported_media_type` (`415`) and `rate_limited` (`429`). Handlers never
switch on error codes (contract C1 of Milestone 0006); the command bridge maps
the outcome. See
[ADR 0004 §7](/docs/adr/0004-admin-console-reconciliation.md).

### C5. Privacy / masking rules

The backend decides masking; the frontend renders what it receives and never
reconstructs masked data. After the hash-only ruling: every role sees only the
coarse display IP network (`ip_coarse`, IPv4 `/24` / IPv6 `/48`) — there is **no
full-IP surface** (`ips:read_full` dropped). Raw fingerprint components
(canvas/audio/font/WebGL) are never stored and never returned. Masked-out fields
are **absent** from JSON (not `null`). `admin::MaskingService`/`PrivacyPolicy`
are the single place masking lives, applied identically by the live API and
exports. **Amended 2026-12-03, Task 05.0:** every identity response carries only
an opaque per-table surrogate `id` (lowercase 32-hex); the stored HMAC hashes
(`visitor_id_hash`, `fingerprint_hash`, `ip_hash`, `client_id_hash`) stay
server-side and never appear in any response, error, log, audit row, or URL (so
the matrix shows no `ip_hash` to any role). See
[ADR 0004 §11](/docs/adr/0004-admin-console-reconciliation.md).

### C6. Roles & permissions model

Two roles map directly onto the as-built `ControlSet`: `admin` ==
`ControlSet::Admin`, `read-only` == `ControlSet::User`. No new roles, no DB
`CHECK` change. The backend authorizes **only** on the four registry
`Permission` values (`read`, `write`, `migrate`, `manage_users`) via
`AccessGuard`; the canonical user-management permission is `manage_users`
(resolving `console_users:manage`). The fine-grained permission names survive
**only** as a documented UI-facing mapping onto those four (the `auth.me`
`permissions[]` array drives `PermissionGate`), not as a backend axis.
`ips:read_full` and `settings:write` are dropped. **Amended 2026-12-03, Task
05.0:** the identity explorer is **Admin-only** — `visitor.*`/`fingerprint.*`/
`ip.*` (list, `get`, and every `related`/traversal) carry base
`Permission::write` (`mutating = false`), so `visitor_profiles:read`/
`fingerprints:read`/`ips:read` map to `write`, not `read`; a read-only session
gets `not_authorized` on every identity route. See
[ADR 0004 §5](/docs/adr/0004-admin-console-reconciliation.md).

### C7. Audit logging requirements

One queryable trail, `admin_audit_log`, fed by two writers and read by
`audit.list` — **no third bespoke `AuditLogger`**. (1) The admin runtime installs
`admin::PersistentAuditSink` as the `commands::IAuditSink`, so every mutating
command (`user.*`, admin `link.disable`/`update`, `export.*`) is audited
automatically (one line per attempt, no arg values, contract C6 of 0006).
(2) The admin transport writes `login.success`/`login.failure`/`logout`/
`permission_denied` rows with a `source_ip_hash` (HMAC of the peer, never raw)
and `request_id`. Columns: `occurred_at, console_user, transport, action,
target_type, target_id, source_ip_hash, result, request_id, metadata_json`.
Secrets and argument values never appear. See
[ADR 0004 §8](/docs/adr/0004-admin-console-reconciliation.md).

**Amended 2026-12-03, Task 07.0.** `audit.list` requires an **Admin** session
(`manage_users`), not `read` — the trail is auth-adjacent, so a read-only session
cannot read it. The read projection returns `source` as **presence only** and
never the raw/truncated `source_ip_hash`. A successful `audit.list` records one
bounded, values-free `audit.read` row per session per window. Deletion is the
only mutation on the trail and is **time-only** and off the command path: a
bounded `deleteOlderThan` retention job (injected clock, own connection, one
summary row per pass) governs both `admin_audit_log` and `auth_audit_log` with
`--admin-audit-retention-days` (default 365, hard floor 30; `<= 0`/`< 30` refused
at startup — no "delete everything"). For `user.*` rows the audit `target_id` is
the user's opaque id and the addressing arg `username` is excluded from
`metadata_json.fields`.

**Amended 2026-12-05, Task 08.0 (ruling D4).** `PersistentAuditSink` audits a
mutating/job command only at **submit**. An `export.*` job's async completion and
failure, and an export-result retrieval, are therefore **not** command executions
and are audited explicitly: the job body writes a values-free `<command>.completed`
(rows + outcome) / `<command>.failed` (error code) row, and `GET /exports/{id}`
writes a values-free `export.result.read` row (bounded per session/window). See
[ADR 0004 §11 addendum 2026-12-05](/docs/adr/0004-admin-console-reconciliation.md).

### C8. Non-goals for the MVP milestone

- public self-registration
- full visual design polish
- complex RBAC editor UI
- real-time streaming dashboards
- deleting analytics data from the UI
- exposing raw fingerprint components to any role
- **full/raw IP display or storage** (`ips:read_full` dropped; all IP is coarse/masked)
- **the `enhanced_analytics` redirect interstitial** (dropped; the redirect fast
  path is untouched; fingerprints arrive only via the public tracking endpoint)
- **runtime-mutable settings** (`settings.set`/`settings:write` dropped; Settings
  is read-only over `system.info`)
- a live Fingerprint Pro HTTP client (fixtures only this run)

## Dependency graph

```text
0006 Unified Command Model (prerequisite: command registry, link.*, JobRunner)
        |
        v
01.0 Admin shell + loopback listener + session/CSRF
     + audit WRITE foundation (admin_audit_log + PersistentAuditSink)
     + first-admin bootstrap (CLI)
        |
        v
02.0 Admin API Query Foundation  (route->command adapter, pagination, error envelope)
        |
        +-----------+-----------+-----------+-----------+
        v           v           v           v           v
   03.0 Analytics  04.0 URL   05.0 Visitor/ 06.0 Finger- 07.0 Console
   Dashboard *MVP* Pair       Fingerprint/  print        Users (user.*)
       |        \  Analytics  IP Explorer   Provider &   + Audit READ
       | charts  \ *MVP*      (identity     Suspicion    (audit.list)
       +--------->|           schema+repos) Analyzer
     (MetricCard/ |              |   ^         |
      TimeSeries) |  needs 01.0  |   | schema  |
                  |  audit write |   +---------+
                  |              |  05.0 schema feeds 06.0 tracking write;
                  |              |  06.0 risk data feeds 03.0/05.0 reads
        |         |           |             |           |
        +---------+-----------+-------------+-----------+
                                 |
                                 v
                08.0 Exports, Privacy & Permissions
                (MaskingService; masks/exports data produced by 03.0-07.0)
                                 |
                                 v
                09.0 Tests, CI, and Documentation
                (covers every task above)
```

`01.0` gates everything else (all pages are behind login) **and** now owns the
audit WRITE infrastructure (`admin_audit_log` + `PersistentAuditSink`) so that
`04.0`'s audited disable action and the transport's login/denied events are real
from the start, not stubbed. `02.0` gates `03.0`-`08.0`. `04.0`'s frontend reuses
`03.0`'s `MetricCard`/`TimeSeriesChart` components (edge `03.0 -> 04.0`). `05.0`
defines the identity schema/repositories that `06.0`'s tracking endpoint
**writes** (edge `05.0 -> 06.0`); `06.0`'s risk scores then flow back into
`03.0`'s dashboard metrics and `05.0`'s explorer reads, which reach full fidelity
only once `06.0` lands though their scaffolding does not block on it. `07.0` adds
only the audit READ (`audit.list`) + `user.*` + console-user/audit UI (the audit
write landed in `01.0`).

> **Amended 2026-12-04, Task 06.0 (tracking write-path contract).** The `05.0 →
> 06.0` edge is settled: the identity/tracking tables stay in the admin auth
> database (`<admin-data-dir>/admin_auth.db`) where `05.0` put them, and `06.0`'s
> **public** tracking writer reaches them through a dedicated off-`io_context`
> queue+worker (`tracking::BoundedTrackingQueue` + `tracking::TrackingIngestWorker`,
> modelled on the analytics pipeline), which owns its own SQLite connection; the
> public request path never opens or touches that file. Consequence:
> `--fingerprint-tracking-enabled` has effect only with `--admin-enabled`;
> without it tracking is **forced off with a clear startup message** (the public
> server still starts). The non-default `URL_SHORTENER_ANALYTICS_HASH_SALT`
> requirement is already fatal in admin mode, so a tracking writer always has a
> usable salt (the message never logs the salt). `tracking.available = tracking-enabled AND ≥1
> tracking_event row` — Task 06.0 adds the enabled conjunct in
> `AdminAnalyticsService`. Full ruling in
> [ADR 0004 §10](/docs/adr/0004-admin-console-reconciliation.md).

The first useful milestone — the MVP — is:

```text
React admin shell + safe login + analytics overview + URL pair list + URL pair detail analytics
```

i.e. tasks `01.0 -> 02.0 -> 03.0 (Analytics Overview) -> 04.0 (URL pair list + detail analytics)`.

## File map

File names are snake_case; public headers live under
`include/url_shortener/<module>/`; every `.cpp` is listed in `sources.cmake`
(C++17). See [ADR 0004 §13](/docs/adr/0004-admin-console-reconciliation.md).

```text
web/admin/                                   # React admin console (npm; decoupled from CMake/CTest)
  package.json, tsconfig.json, vite.config.ts, index.html, vitest.config.ts, playwright.config.ts
  src/
    main.tsx
    app/            App.tsx, router.tsx, providers.tsx, config.ts
    auth/           AuthProvider.tsx, ProtectedRoute.tsx, PermissionGate.tsx, useAuth.ts
    api/            apiClient.ts, authApi.ts, analyticsApi.ts, urlPairsApi.ts,
                     visitorProfilesApi.ts, fingerprintsApi.ts, ipsApi.ts,
                     consoleUsersApi.ts, auditLogApi.ts, exportsApi.ts, schemas.ts
    components/     layout/, ui/, analytics/, tables/, privacy/, admin/, audit/
    pages/          LoginPage, DashboardPage, AnalyticsOverviewPage, LinkAnalyticsPage,
                     LinkDetailPage, UrlPairsPage, VisitorProfilesPage(+Detail),
                     FingerprintsPage(+Detail), IpAddressesPage(+Detail), ReferrersPage,
                     SecurityAnalyticsPage, ConsoleUsersPage, AuditLogPage, SettingsPage
    model/          auth.ts, analytics.ts, urlPair.ts, visitorProfile.ts, fingerprint.ts,
                     ipAddress.ts, auditLog.ts, consoleUser.ts, exportJob.ts,
                     pagination.ts, filters.ts, permissions.ts
    hooks/          useDateRange.ts, usePagination.ts, useSearchParamsState.ts, useDebouncedValue.ts
    test/           msw/handlers.ts, msw/server.ts, fixtures/, setupTests.ts
  e2e/              login.spec.ts, dashboard.spec.ts, permissions.spec.ts, url-pairs.spec.ts

web/tracker/                                 # Minimal public, unauthenticated tracker (task 06.0; ThumbmarkJS)
  package.json
  src/                fingerprint_client.ts, send_beacon.ts

include/url_shortener/admin/ , src/admin/    # Admin backend: services + thin route->command adapters
  http/           admin_router_builder, admin_route_registry, admin_session_middleware,
                  admin_csrf, admin_static_assets, admin_auth_endpoints, admin_command_endpoints
  service/        admin_auth_service, admin_analytics_service, masking_service,
                  privacy_policy, export_policy
  commands/       admin_command_registration, analytics_commands, identity_commands,
                  user_commands, audit_commands, export_commands
  (no controllers/ holding business logic; no UrlPairsAdminRepository; no AdminCommandBridge
   mapping layer; no AuditLogger — audit is PersistentAuditSink over commands::IAuditSink)

include/url_shortener/fingerprint/ , src/fingerprint/   # Provider + suspicion engine (task 06.0)
  fingerprint_envelope, i_fingerprint_provider, fingerprint_normalizer,
  suspicion_analyzer, risk_score, i_fingerprint_pro_client
  providers/      fingerprint_pro_provider, thumbmark_provider, noop_fingerprint_provider

include/url_shortener/tracking/ , src/tracking/         # Public tracking ingest HANDLERS (task 06.0)
  tracking_handlers        (registered in the PUBLIC RouteRegistry; not registry commands)

include/url_shortener/storage/ , src/storage/{inmemory,sql,sqlite,postgres}/   # New admin ports + adapters
  i_visitor_profile_repository, i_fingerprint_repository, i_ip_address_repository,
  i_tracking_event_repository, i_admin_audit_repository, i_admin_analytics_repository

src/storage/sql/migrations/                  # SQLite/shared (next free after 005_auth_tables)
  007_admin_identity.sql, 006_admin_audit_log.sql
db/migrations/postgres/                       # Postgres (next free after 005_index_links_id)
  007_admin_identity.{up,down}.sql, 006_admin_audit_log.{up,down}.sql

core/config.hpp + src/cli_parser.cpp          # ServerConfig::admin block + fingerprint flags/env (ADR 0004 §1, §10)

tests/
  unit/admin/, integration/admin/, contract/admin/, unit/fingerprint/,
  integration/tracking/, fixtures/fingerprints/
  (CTest target prefixes: admin__<stem>, fingerprint__<stem>, tracking__<stem>)

docs/admin-console/                          # Task 09.0
  README.md, react-architecture.md, admin-api.md, fingerprinting.md,
  security-and-privacy.md, local-development.md, testing.md, screens.md

.github/workflows/admin-console.yml          # Task 09.0
```

## Global acceptance criteria

- [ ] The admin console is served only by the loopback admin listener
      (`--admin-port`, `127.0.0.1` by default); the public `0.0.0.0` listener
      never serves `/admin`, login, or any `manage_users` command.
- [ ] CLI/TUI/stdio modes bind no socket, including no admin listener (contract
      C5 of Milestone 0006).
- [ ] Anonymous requests to `/admin/api/v1/*` (except `POST /auth/login`) get
      `not_authenticated`; mutating requests without a valid `X-CSRF-Token` get
      `csrf_failed`.
- [ ] Admin and read-only users can log in and are redirected to `/admin/dashboard`.
- [ ] Read-only users do not see admin-only navigation (Console Users, Audit Log
      — amended 2026-12-03, Task 07.0) or admin-only actions.
- [ ] All list endpoints support pagination, sorting, and the shared error
      format (`invalid_request` for a bad field), bucket `hour|day|week`.
- [ ] The dashboard and analytics overview render real data and a correct zero-state on an empty database.
- [ ] URL pairs are paginated, searchable (by slug and target), addressed by
      slug, and support an admin-only, audit-logged disable action.
- [ ] Visitor profiles, fingerprints, and IP addresses are browsable **by Admins
      only** (amended 2026-12-03, Task 05.0): a read-only session gets
      `not_authorized` on every identity route and sees no identity navigation,
      keeping only the aggregate counts on the dashboard and per-link pages.
      Identity responses carry coarse IP (`ip_coarse`) and opaque per-table
      surrogate ids only — no `*_hash` and no full IP for any role — and raw
      fingerprint components are never returned.
- [ ] The `IFingerprintProvider` abstraction supports Fingerprint Pro and
      ThumbmarkJS without business-logic changes; Fingerprint Pro verification is
      exercised against fixtures only.
- [ ] `SuspicionAnalyzer` produces deterministic risk scores/levels/reasons covering normal, suspicious, and inconsistent fingerprint fixtures.
- [ ] The public tracking endpoints write `tracking_event` best-effort, are
      rate/size-limited, and never affect the redirect fast path
      (`commands__80`-style isolation test stays green).
- [ ] Admins can manage console users (create/disable/enable/reset password/change
      role) via `user.*` (`manage_users`); read-only users cannot. Passwords are
      operator-supplied secret args (12..1024 bytes, zeroised, never logged); the
      last active Admin cannot be disabled or demoted; reset revokes sessions
      (amended 2026-12-03, Task 07.0).
- [ ] Every sensitive action (login, permission-denied, user management, URL pair
      mutation, export) appears in the single `admin_audit_log` trail, with no
      argument values or secrets; `audit.list` is Admin-only, never returns the
      raw `source_ip_hash`, and the trail is time-only retained with an anti-wipe
      floor (amended 2026-12-03, Task 07.0).
- [ ] Aggregate analytics, URL pair, and (admin-only, `write`-gated) raw
      redirect-event exports work and apply the same `MaskingService` as the live API.
- [ ] No raw session token, password, Fingerprint Pro API key, or raw IP is ever
      logged or persisted (secret-scan pass).
- [ ] CI runs frontend lint/typecheck/unit/build/e2e-smoke (decoupled npm jobs)
      and backend build/unit/integration/contract jobs.
- [ ] `docs/admin-console/` documents local setup, first-admin creation,
      fingerprint provider configuration, and privacy/export policy.
