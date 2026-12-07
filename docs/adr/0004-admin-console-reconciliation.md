# 0004 - Admin Console Reconciliation

> **Status:** Accepted
>
> **Accepted:** 2026-12-02 (implement-milestone Phase R rulings)
>
> **Date:** 2026-12-02
>
> **Supersedes:** _(none)_ - **reconciles** the as-written Milestone 0002
> plan/specs (authored 2026-09-21) against the as-built code shipped by
> [Milestone 0006](/docs/roadmap/0006-unified-command-model-and-tui/plan.md)
>
> **Superseded by:** _(none)_
>
> **Amends:** [ADR 0002](/docs/adr/0002-unified-command-model.md) (narrow:
> `manage_users` over the admin transport)
>
> **Roadmap:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
>
> **Depends on:** [ADR 0002 - Unified Command Model](/docs/adr/0002-unified-command-model.md),
> [ADR 0003 - TUI](/docs/adr/0003-tui-framework-and-architecture.md)

## Context

Milestone 0002 (Admin Console) was fully decomposed on 2026-09-21 - nine Tasks,
~37 subtasks, seven planned supporting spec docs - **before** Milestone 0006
(unified command model, ADR 0002/0003) landed. An as-built reconnaissance pass
(2026-12-02) found contract-level conflicts with the shipped code in every
implementation Task:

1. The specs put business logic in `src/admin/controllers/*` with bespoke
   per-endpoint error mapping and a `UrlPairsAdminRepository`. The shipped code
   funnels all external behaviour through `commands::CommandRegistry` + services,
   with REST as a thin route->command adapter
   (`src/http/handlers/command_handlers.cpp`, `src/http/command_bridge.cpp`).
2. The specs assumed the console would be served from the single public
   `0.0.0.0` listener and relied on an unbuilt "safe-login" HTTP surface. The
   as-built `AuthBrokerService` is explicitly local-only, the public listener
   has no authentication, and ADR 0002 states "`manage_users` commands are
   always refused over REST."
3. The specs stored raw-ish identity data (full IP under `ips:read_full`, raw
   fingerprint components, an `enhanced_analytics` redirect interstitial). The
   codebase stores hash-only analytics (`client_id_hash`, HMAC) and protects the
   redirect fast path (`commands__80_redirect_isolation_test`).
4. The specs' permission model (two roles + thirteen fine-grained permissions,
   with a `console_users:manage` vs `manage_users` contradiction) does not match
   the as-built `ControlSet{Admin,User}` and registry `Permission{read, write,
   migrate, manage_users}`.
5. The specs used `minute|hour|day` granularity and a `validation_error` error
   code; the shipped analytics use `hour|day|week` with a 366-day cap
   (`AggregateQueryValidator`) and the command layer's invalid-field code is
   `invalid_request` (`error_codes.cpp`).

The user issued four final rulings on 2026-12-02 (recorded in
[status.md](/docs/roadmap/0002-admin_console/status.md), **not reopened here**):
registry commands for the backend shape; a separate loopback admin listener;
hash-only identity data with no redirect-path change; all nine Tasks in scope
with Fingerprint Pro behind a provider interface (fixtures only). This ADR turns
those rulings into concrete, buildable contracts and is, together with the
amended
[plan.md](/docs/roadmap/0002-admin_console/plan.md), the **authoritative** design
for Milestone 0002. The seven planned supporting spec docs will not be written.

## Decision

### 1. Admin transport: a dedicated loopback listener over the one command registry

A new HTTP listener serves the admin console, separate from the public
application listener and bound to loopback by default.

**Configuration (new `ServerConfig::admin` block, parsed from CLI flags/env in
`src/cli_parser.cpp`; there is no general app YAML - storage YAML stays
backend-only).**

| Flag | Env | Default | Meaning |
|---|---|---|---|
| `--admin-enabled` | - | `false` | Constructs the admin listener. Off by default (security-load-bearing, like `--command-api-enabled`). |
| `--admin-bind-address` | - | `127.0.0.1` | Admin listener bind address. Non-loopback values require an explicit, logged acknowledgement and are discouraged (the auth broker is local-only, CLAUDE.md). |
| `--admin-port` | - | `9000` | Admin listener TCP port. |
| `--admin-assets-dir` | - | `web/admin/dist` | Static SPA root served under `/admin`. |
| `--admin-session-idle-seconds` | - | `1800` | Idle-timeout window for an admin session. |
| `--admin-session-absolute-seconds` | - | `28800` | Absolute session lifetime (passed to `AuthBrokerService` as `sessionLifetime`). |
| `--admin-login-rate-limit` / `--admin-login-rate-window-seconds` | - | `10` / `60` | Per-(peer,username) login attempt throttle. |
| - | `URL_SHORTENER_ADMIN_CSRF_KEY` | random per start | HMAC key used to derive CSRF tokens from session ids. Secret; never logged. |

The admin TLS settings reuse the existing `TlsConfig` shape under
`ServerConfig::admin` when the operator fronts the admin port with TLS; the
default is plain HTTP on loopback.

**Composition (contract C11 preserved).** The admin listener obtains its
`commands::CommandRegistry` from the one builder,
`composition::build_command_runtime`, exactly as `serve-stdio`/`tui` do - it
**never** builds its own registry and shares the process-wide `JobRunner` and
audit sink. `build_command_runtime` gains one optional field,
`CommandRuntimeOptions::admin` (an `AdminRuntimeServices` bundle of the admin
service/repository dependencies and the `AuthBrokerService`); when present, the
builder additionally registers the admin command descriptors (section 5) into
the same registry. The public REST/CLI/TUI/stdio runtimes pass **no** admin
options, so their registries never contain the admin commands at all - the only
surface that exposes them is the admin listener. This is the clean separation
that keeps the public command API (`POST /api/v1/commands`) free of admin
commands without a second builder.

The admin listener is a dedicated acceptor built only in server mode, at the
same point in `main.cpp` where `HttpServer` is constructed (after every one-shot
short-circuit), so `cmd`/`tui`/`serve-stdio` bind nothing (contract C5
preserved). It is a sibling `AdminHttpServer` (own loopback acceptor on the
shared `io_context`) whose sessions dispatch to the admin `Router` built by
`admin::AdminRouterBuilder::buildAdminRouter(...)`. Because it is a **separate
port with its own router**, `/admin/...` can never fall into the public router's
generic `/{path}` URI-store fallback (they are different acceptors); the admin
router's own terminal handler returns `404 not_found`, never the URI store.

**Route registration.** Admin routes are registered in a dedicated
`admin::AdminRouteRegistry` (mirroring `RouteRegistry`) so admin API docs can be
generated independently; they are **not** added to the public `RouteRegistry`
(which drives `docs/api/README.md`). The admin router registers, first-match
wins: `/admin/api/v1/auth/*` (transport auth, section 4) -> `/admin/api/v1/*`
(command adapters, section 6) -> `/admin` + `/admin/assets/*` static SPA -> a
`404` terminal.

**Static assets (`AdminStaticAssetsHandler`, serving `--admin-assets-dir`).**
Only `GET`/`HEAD`. The requested sub-path is percent-decoded, rejected if it
contains a `..` segment, a NUL, a backslash, or a leading `/` after joining, then
canonicalised and confined component-wise to the assets root (a resolved path
outside the root, including via a symlink, is `404`). Dotfiles are never served.
History fallback: a non-asset, non-API `GET` returns `index.html` (SPA routing).
Cache headers: fingerprinted bundle files under `/admin/assets/*` get
`Cache-Control: public, max-age=31536000, immutable`; `index.html` and the SPA
fallback get `Cache-Control: no-cache`. Static assets require **no** session
(the login page must load unauthenticated); the API under `/admin/api/v1/*` does
(section 4).

### 2. Session model

Authentication (turning credentials into a session) and the cookie/CSRF
lifecycle are **transport responsibilities of the admin listener** - exactly as
the ADR 0002 transport guide assigns them ("the adapter supplies a
`CallerContext` whose `control_set` was fixed by the composition/auth layer...
derived from the authenticated session"). They are implemented in
`admin::AdminSessionMiddleware` + `admin::AdminAuthService` directly over the
existing `AuthBrokerService` (reused unchanged, hash-only persistence
preserved). The business logic (`verifyPassword`/`createSession`/
`introspectToken`/`revokeToken`) stays in the security service; the admin code
adds no credential logic of its own (honouring ruling 1's "commands + services,
no bespoke controllers-with-logic").

| Aspect | Decision |
|---|---|
| Cookie name | `admin_session` |
| Cookie value | the raw `AuthBrokerService` session token (64-hex). Persisted only as its SHA-256 hash by the broker; the raw value lives only in this `HttpOnly` cookie and is re-introspected per request. |
| Cookie attributes | `HttpOnly`; `SameSite=Strict`; `Path=/admin`; `Max-Age` = `--admin-session-absolute-seconds`. `Secure` is set **iff** the admin connection is TLS (omitted on the default plain-HTTP loopback listener, otherwise the browser would never send it to `http://127.0.0.1` and login is impossible). |
| CSRF token | derived, not stored: `csrf = hex(HMAC-SHA256(URL_SHORTENER_ADMIN_CSRF_KEY, session.id))`. Recomputable per request from the session id, so no `auth_sessions` schema change. Delivered to JS in the `auth.me` response body (synchronizer-token pattern; the session cookie is `HttpOnly` and unreadable by JS). |
| CSRF header | `X-CSRF-Token`, required on every mutating method (`POST`, `PATCH`, `PUT`, `DELETE`) under `/admin/api/v1/*` except `POST /admin/api/v1/auth/login`. Validated by recomputing the HMAC and constant-time comparing; a miss is `403 csrf_failed`. |
| Idle expiry | `now - session.lastUsedAt > --admin-session-idle-seconds` -> treated as unauthenticated (`401 not_authenticated`). Enforced by the middleware; `AuthSession.lastUsedAt` is bumped on each successful introspection (existing behaviour). |
| Absolute expiry | `AuthBrokerService` `sessionLifetime = --admin-session-absolute-seconds`; `introspectToken` already fails an expired session. |
| Login throttling | a dedicated `IRateLimiter` keyed `admin_login:<peer>:<username>` with `--admin-login-rate-limit`/window (reuses the rate-limiter port and the create-throttle pattern). Over-limit -> `429 rate_limited`, no credential check. |
| Login errors | generic (`AuthBrokerService::verifyPassword` already returns an indistinguishable failure for unknown-user / inactive / wrong-password). The API returns a fixed `401 not_authenticated` "invalid credentials" with no field detail. |
| session -> `CallerContext` | `{ principal = user.username, control_set = user.controlSet, transport = "admin" }`. `control_set` (`Admin`/`User`) is the **sole** authorization input the registry reads (contract C7); the username is diagnostic only. |

**Secrets rule.** The raw session token and the submitted password never enter a
`CommandRequest`, `CommandResult`, `AuditRecord`, or any log. This is why
`auth.login`/`auth.logout` are transport endpoints rather than generic commands
(the command model has no secret side-channel for the transport to receive a
freshly minted token, and `CommandResult::result_json` is returned to the
browser and could be traced); `auth.me` **is** a command because it carries no
secret. See section 4.

### 3. Narrow amendment to ADR 0002 (`manage_users` over the admin transport)

ADR 0002 section "Authorization" currently states:

> "...and `manage_users` commands are always refused over REST."

This ADR amends that sentence to read, in effect:

> "...and `manage_users` commands are refused over the **public** command API
> (`POST /api/v1/commands` and the resource routes); they are permitted **only**
> over the session-authenticated admin transport (ADR 0004), where the
> `CallerContext` is derived from a logged-in `Admin` session."

Concretely: the public command bridge keeps `rest_policy_refusal`
(refuse any `manage_users` descriptor for every role/peer, `src/http/command_bridge.cpp`).
The admin transport does **not** apply that refusal; its session-derived
`CallerContext` is authorized normally inside `CommandRegistry::execute`
(`AccessGuard::requireUserManagement`). The public `0.0.0.0` listener never
serves `/admin`, login, or `manage_users`. ADR 0002 gets a one-line
`> **Amended by:** [ADR 0004] ...` header pointer (the only edit to it).

> **Amended 2026-12-03, Task 07.0 (T-190/T-201).** "Only over the admin
> transport" is enforced by three mechanisms, **none** of which reads the
> `CallerContext.transport` string (it is diagnostic, never an authorization
> input): (1) **registration isolation** - `user.*` descriptors are registered
> only when `CommandRuntimeOptions::admin` is present, so the public, `cmd`,
> `serve-stdio`, and `tui` runtimes never contain them and answer
> `command.not_found`; (2) the public bridge's `rest_policy_refusal` (refuses any
> `manage_users` descriptor, even for a loopback Admin peer); (3) the
> `manage_users` permission checked by `AccessGuard` inside
> `CommandRegistry::execute` for the admin session's `control_set`. The
> first-admin CLI remains the only local user-touching path.

### 4. Transport auth endpoints (not generic commands)

Served by `admin::AdminAuthEndpoints` on the admin listener, backed by
`AdminAuthService`/`AuthBrokerService`. Error bodies use `makeApiErrorResponse`
(section 7).

| Route | Behaviour | Audit |
|---|---|---|
| `POST /admin/api/v1/auth/login` | Body `{username, password}`. Throttled (section 2). On success: `createSession`, set `admin_session` cookie, return `200 {username, role, permissions[], csrf_token}` (no token in the body). On failure: `401 not_authenticated`. Exempt from the session requirement. | `login.success` / `login.failure` into `admin_audit_log` (section 8) with `source_ip_hash`. |
| `POST /admin/api/v1/auth/logout` | Reads the cookie, `revokeToken`, clears the cookie, `204`. CSRF required. | `logout` |
| `GET  /admin/api/v1/auth/me` | Executes the `auth.me` command as the session caller; augments the result with the derived `csrf_token`. `200 {username, role, permissions[], csrf_token}`. | none (read) |

`permissions[]` is a **derived** UI hint computed from the role (section
"Permission model"), not a backend boundary.

**First-admin bootstrap.** Reuses `FirstAdminBootstrap` unchanged, exposed as a
**local one-shot CLI** subcommand `url_shortener admin-create-first-admin
--username <u> --password-stdin` (password read from stdin, never argv, never
logged; fails with `AdminAlreadyExistsError` once an active admin exists). It is
never reachable over HTTP (CLAUDE.md local-only). **Wired and tested by Task
01.0** (login is impossible without it); **documented by Task 09.0** in
`docs/admin-console/`. Subsequent accounts are managed by the `user.*` commands
(Task 07.0).

### 5. Permission model

No new roles, no DB `CHECK` change (`control_set IN ('admin','user')` stays). The
plan's two roles and thirteen fine-grained permissions reconcile onto the
as-built model as follows:

- `admin` role == `ControlSet::Admin`; `read-only` role == `ControlSet::User`.
- The thirteen fine-grained permission names survive **only** as a
  documented, UI-facing mapping onto the four registry `Permission` values; they
  are not a backend authorization axis. The `/admin/api/v1/auth/me`
  `permissions[]` array is computed from the role for `PermissionGate` to hide
  controls; the backend authorizes solely on the registry `Permission` via
  `AccessGuard`.
- Canonical user-management permission is `manage_users` (resolving the
  `console_users:manage` vs `manage_users` contradiction).
- `ips:read_full` is **dropped** (superseded by ruling 3 - there is no full-IP
  surface). `settings:write` is **dropped** (settings are read-only, section 9).
- **Amended 2026-12-03, Task 05.0.** The identity explorer is **Admin-only**
  (user ruling): `visitor_profiles:read` / `fingerprints:read` / `ips:read` map
  to the registry `write` permission, not `read`, so every
  `visitor.*`/`fingerprint.*`/`ip.*` command — list, single-record `get`, and
  every `related`/traversal — is held by Admin only. Read-only users keep the
  aggregate identity counts already shown on the dashboard (Task 03.0) and the
  per-link pages (Task 04.0) but get no identity explorer pages and no identity
  route returns data to them (a read-only attempt → `not_authorized`, with a
  bounded values-free audit row, section 8). This is expressed as a uniform base
  `Permission::write` on those commands (`mutating = false`) — the registry value
  that means "Admin" (precedent: `exports:create_raw`) — not a `permission_for`
  hook, because every argument value requires Admin; the transport adds no
  permission layer.

UI-permission -> registry-`Permission` mapping (documented, for `permissions[]`):

| UI permission(s) | Registry `Permission` | Roles that hold it |
|---|---|---|
| `analytics:read`, `url_pairs:read`, `settings:read`, `exports:create_aggregate` | `read` | Admin, User |
| `url_pairs:write`, `visitor_profiles:read`, `fingerprints:read`, `ips:read`, `exports:create_raw` | `write` (Admin-only; the `:read` label is UI-facing) | Admin |
| `console_users:manage`, `audit_log:read` (amended 2026-12-03, Task 07.0: the audit log is Admin-only) | `manage_users` | Admin |

(`exports:create_raw` is modelled as a `read` base command whose
`permission_for` hook raises to `write` for raw/full export types, so only Admin
can run it - see section 5's export commands.)

### 6. Command catalog for Milestone 0002

All admin behaviour below is a `CommandDescriptor` + handler (ADR 0002), reusing
Milestone 0006 commands wherever they already do the job. New admin commands use
dotted groups outside the 0006 namespaces. Unless noted, result objects carry
**only** hashes/coarse/masked values (ruling 3). Perm is the base
`Permission`; `->write` denotes a `permission_for` raise.

**Reused 0006 commands (no change):** `link.list`, `link.get`, `link.update`,
`link.enable`, `link.disable`, `link.stats`, `link.export` (+ `JobRunner`) for
URL-pair list/detail/mutation/export; `db.rows` on `click_events` for raw
redirect-event browse (CLI/TUI/`POST /api/v1/commands`); `system.info` for the
read-only Settings view; `job.get`/`job.list`/`job.cancel` for export-job polling.

> **Amended 2026-12-02, Task 04.0 (T-158/T-159).** The admin per-link
> **recent-events route** (`.../analytics/links/{slug}/events`) is **not** backed
> by `db.rows`. As-built, `db.rows` on `click_events` scopes by the free-text `q`
> (a substring over `slug` OR `domain`) and always emits the stable
> `client_id_hash`, so it would bleed other links' events and expose a cross-link
> visitor-correlation oracle to any read session. The route is served by the new
> `analytics.link_events` command, which filters by **exact** slug through
> `analytics::ClickEventQuery::slug` (`IClickEventRepository::ListEvents`, not
> modified) and projects `event_id, occurred_at, status_code, domain, referrer,
> user_agent` only — `client_id_hash` is **omitted** for every role.

**Link addressing decision (0006 D1).** `link.update`/`enable`/`disable`/`stats`
do **not** gain an `id` arg; the console addresses links by **slug** (the stable
`^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$` slug is URL-safe), so `{url_pair_id}` in the
old specs becomes `{slug}`. `link.list` already returns a per-item `stats`
sub-object (`total_redirects`, `redirects_24h`, `redirects_7d`,
`last_accessed_at`), so the URL-pair list gets Redirect Count and Last Redirect
**per row with no N+1 and no new command**; Unique Visitors per row comes from a
single batch-by-slug query against the identity tables (section 7), read `0`
until populated.

| Command | Perm | Kind | Args (ArgSpec) | Result (shape) | Task |
|---|---|---|---|---|---|
| `auth.me` | `read` | sync | - | `{username, role, permissions[]}` (transport adds `csrf_token`) | 01.0 |
| `analytics.overview` | `read` | sync | `from?`,`to?` (epoch s), `bucket?`(`hour`\|`day`\|`week`), `slug?`, `link_id?` | `{range{from,to,bucket}, totals{...}, series{redirects[],suspicious[]}, tracking{available}}` (totals in section 7) | 03.0 |
| `analytics.links` | `read` | sync | list filters as `link.list` + `from?`,`to?` | `{items:[{slug,url,created_at,redirects,unique_visitors,unique_ips,unique_fingerprints,last_redirect,suspicious_pct,status}], offset,limit,total}` | 04.0 |
| `analytics.link` | `read` | sync | `slug`, `from?`,`to?` | per-link detail summary | 04.0 |
| `analytics.link_timeseries` | `read` | sync | `slug`,`from?`,`to?`,`bucket?` | `{buckets:[{bucket_start,count}]}` (from `GetAggregateStats` time buckets) | 04.0 |
| `analytics.link_referrers` | `read` | sync | `slug`,`from?`,`to?`,`offset?`,`limit?` | `{items:[{referrer,count}],total}` (admin analytics read) | 04.0 |
| `analytics.link_visitors` | `write` (Admin-only; amended 2026-12-03, Task 05.0: a visitor traversal) | sync | `slug`,`offset?`,`limit?` | `{items:[visitor-summary],total}` with surrogate `visitor_id`, never a hash | 04.0, changed in 05.0 |
| `analytics.link_events` | `read` | sync | `slug`,`from?`,`to?`,`status_code?`,`offset?`,`limit?` | `{items:[{event_id,occurred_at,status_code,domain,referrer,user_agent}],offset,limit,total}` (exact-slug; **no** `client_id_hash`) | 04.0 |
| `visitor.list` | `write` | sync | paging/sort, `risk_level?` (enumerated; **no** `q`) | `{items:[VisitorProfileView],offset,limit,total}` (surrogate `id` only; **no** `*_hash`) | 05.0 |
| `visitor.get` | `write` | sync | `id` | `VisitorProfileView` + `{related:{fingerprints_total,ips_total,events_total}}` | 05.0 |
| `visitor.related` | `write` | sync | `id`, `relation`(`events`\|`fingerprints`\|`ips`, constant per route), paging | `{items[],total}` | 05.0 |
| `fingerprint.list` | `write` | sync | paging/sort, `provider?`,`risk_level?` (enumerated; **no** `q`) | `{items:[FingerprintView],...}` (surrogate only; never raw components, never `*_hash`) | 05.0 |
| `fingerprint.get` | `write` | sync | `id` | `FingerprintView` + normalized allowlisted signals + `risk_reasons[]` | 05.0 |
| `fingerprint.related` | `write` | sync | `id`, `relation`(`events`\|`ips`\|`regenerations`, constant per route), paging | `{items[],total}` | 05.0 |
| `ip.list` | `write` | sync | paging/sort, `risk_level?` (enumerated; **no** `q`) | `{items:[IpView(coarse `ip_coarse` + surrogate `id`; **no** `ip_hash`)],...}` | 05.0 |
| `ip.get` | `write` | sync | `id` | `IpView` (coarse `ip_coarse` + surrogate `id`; **no** `ip_hash`) | 05.0 |
| `ip.related` | `write` | sync | `id`, `relation`(`events`\|`fingerprints`\|`visitors`, constant per route), paging | `{items[],total}` | 05.0 |
| `user.list` | `manage_users` | sync | paging | `{items:[{username,role,status,created_at,last_login_at}],total}` (never a hash) | 07.0 |
| `user.create` | `manage_users` | sync, Mut | `username`,`password`(secret),`role`(`admin`\|`read-only`) | `{username,role,status,created_at}` | 07.0 |
| `user.disable` | `manage_users` | sync, Mut | `username` | user summary | 07.0 |
| `user.enable` | `manage_users` | sync, Mut | `username` | user summary | 07.0 |
| `user.reset_password` | `manage_users` | sync, Mut | `username`,`password`(secret) | user summary (no hash) | 07.0 |
| `user.set_role` | `manage_users` | sync, Mut | `username`,`role`(`admin`\|`read-only`) | user summary | 07.0 |
| `audit.list` | `manage_users` | sync | `from?`,`to?`,`user?`,`action?`,`result?`,`target_type?`,`target_id?`,`offset?`,`limit?` | `{items:[AuditView],total}` (Admin-only; `AuditView` carries **no** `source_ip_hash` — presence only — amended 2026-12-03, Task 07.0) | 07.0 |
| `export.analytics` | `read` | job | `format`(`csv`\|`json`),`from`,`to`,`bucket?`,filters | job -> `{rows,data\|path}` | 08.0 |
| `export.events` | `read` ->`write` | job | `format`(`csv`\|`json`),`slug?`,`from`,`to` | job -> `{rows,data\|path}` (masked rows; `->write` for raw-event export = Admin only) | 08.0 |

`user.*` services extend the existing `UserManagementService` with `enable`,
`setRole`, and `resetPassword` methods (new methods, same hash-only contract);
`createUser`/`listUsers`/`deactivateUser` already exist. `user.*` commands bear
the submitted password only in `args` (never audited - `AuditRecord` carries no
arg values, contract C6 - and never echoed in a result); the admin transport
must not enable request-body logging.

> **Amended 2026-12-03, Task 07.0 (T-188/T-189/T-191/T-196/T-203).** The
> `password` arg of `user.create`/`user.reset_password` is marked `secret` on its
> `ArgSpec`: the command layer never logs, traces, echoes in an error, audits
> (names only), persists in a job/record, or returns its value, and zeroises the
> plaintext after hashing; length is 12..1024 bytes (violation -> `invalid_request`
> naming the field only). `user.*` ArgSpecs are closed sets and `role` is a
> strict two-value enum (`admin`\|`read-only`, no default-to-Admin). Users are
> addressed by an immutable, lower-cased, unique, non-reusable `username`
> (one canonical grammar `^[a-z0-9][a-z0-9._-]{2,63}$`, shared with the
> first-admin CLI and a new `{username}` path-token kind); the audit `target_id`
> is the user's **opaque id** and the addressing arg `username` is excluded from
> `metadata_json.fields`. The last active Admin cannot be disabled or demoted
> (one `BEGIN IMMEDIATE` transaction); `disable`/`reset_password`/`set_role`
> revoke the target's sessions (`reset_password` required; a self-reset re-logs
> the actor in); `enable` never resurrects sessions. Step-up re-authentication is
> out of this milestone (residual risk, T-202). See Task 07.0 subtasks 01-02.

> **Amended 2026-12-03, Task 05.0 (T-167/T-168/T-170/T-171/T-180).** The
> `visitor.*`/`fingerprint.*`/`ip.*` commands carry base `Permission::write`
> (Admin-only; section 5), `mutating = false`. Their args are paging + a fixed
> `sort_by` allowlist + exact-match **enumerated** filters only — there is **no**
> free-text `q`, no `LIKE`/substring/prefix on any column, and a full hash
> supplied as a filter is `invalid_request` (T-170). Every response carries only
> the **opaque per-table surrogate `id`** (lowercase 32-hex, grammar
> `^[0-9a-f]{32}$`, not derived from any hash); the stored HMAC join keys
> (`visitor_id_hash`, `fingerprint_hash`, `ip_hash`) stay server-side and never
> appear in any response, error, log, audit row, or URL (T-168). IP display is
> the coarse network (`ip_coarse`, IPv4 `/24` / IPv6 `/48`); no `ip_hash` is
> returned. The `{id}` path segment is a **new template-token kind** (section 7)
> with its own grammar/validator; `relation` is a fixed literal sub-path
> (one declared route per relation), never a captured variable. `current_risk_*`
> / `*_count` / signal values are written only by Task 06.0's tracking pipeline
> and are never settable through any command argument (T-180); reads return the
> real stored column (`0`/`low`/empty pre-06.0). Identity reads use a tighter
> per-session rate budget and are audited values-free and bounded (section 8).

**Not commands (deliberate, same rationale as the redirect fast path):**
`auth.login`/`auth.logout` (carry the raw token secret; section 4); the public
tracking ingest endpoints (section 10); the Fingerprint/Suspicion services
(section 10) which run inside the tracking handler.

### 7. REST mapping and error envelope

`/admin/api/v1/...` routes are thin adapters (one place each, in the style of
`command_handlers.cpp`): percent-decode the query/body into a `commands::args_builder`
object, call the registry, render with the command bridge. No controller holds
business logic; no per-endpoint error switch.

| Admin route | Command |
|---|---|
| `GET /admin/api/v1/analytics/overview` | `analytics.overview` |
| `GET /admin/api/v1/url-pairs` | `link.list` |
| `GET /admin/api/v1/url-pairs/{slug}` | `link.get {slug}` |
| `PATCH /admin/api/v1/url-pairs/{slug}` | `link.update` / `link.enable` / `link.disable` `{slug}` |
| `GET /admin/api/v1/analytics/links` | `analytics.links` |
| `GET /admin/api/v1/analytics/links/{slug}` | `analytics.link` |
| `GET /admin/api/v1/analytics/links/{slug}/timeseries` | `analytics.link_timeseries` |
| `GET /admin/api/v1/analytics/links/{slug}/referrers` | `analytics.link_referrers` |
| `GET /admin/api/v1/analytics/links/{slug}/visitors` | `analytics.link_visitors` |
| `GET /admin/api/v1/analytics/links/{slug}/events` | `analytics.link_events {slug}` (exact-slug; no `client_id_hash` — amended 2026-12-02, Task 04.0; was `db.rows`) |
| `GET /admin/api/v1/visitor-profiles[ /{id} , /{id}/{events\|fingerprints\|ips} ]` | `visitor.list` / `visitor.get {id}` / `visitor.related {id}` (Admin-only; `{id}` token kind; relation is a fixed literal sub-path — amended 2026-12-03, Task 05.0) |
| `GET /admin/api/v1/fingerprints[ /{id} , /{id}/{events\|ips\|regenerations} ]` | `fingerprint.list` / `.get {id}` / `.related {id}` (Admin-only; `{id}` token kind — amended 2026-12-03, Task 05.0) |
| `GET /admin/api/v1/ips[ /{id} , /{id}/{events\|fingerprints\|visitors} ]` | `ip.list` / `ip.get {id}` / `ip.related {id}` (Admin-only; `{id}` token kind — amended 2026-12-03, Task 05.0) |
| `GET /admin/api/v1/console-users` | `user.list` (one command per route — amended 2026-12-03, Task 07.0) |
| `POST /admin/api/v1/console-users` | `user.create` |
| `PATCH /admin/api/v1/console-users/{username}` | `user.set_role` (body `role`; `{username}` token kind — amended 2026-12-03, Task 07.0) |
| `POST /admin/api/v1/console-users/{username}/reset-password` | `user.reset_password` (body `password`) |
| `POST /admin/api/v1/console-users/{username}/disable` | `user.disable` |
| `POST /admin/api/v1/console-users/{username}/enable` | `user.enable` |
| `GET /admin/api/v1/audit-log` | `audit.list` (Admin-only, `manage_users` — amended 2026-12-03, Task 07.0) |
| `POST /admin/api/v1/exports/{analytics,url-pairs,redirect-events}` | `export.analytics` / `link.export` / `export.events` |
| `GET /admin/api/v1/exports/{id}` | `job.get {id}` |
| `GET /admin/api/v1/settings` | `system.info` |

**Single error envelope.** Failure responses reuse
`url_shortener::makeApiErrorResponse` and the existing command
error-code -> HTTP table (`error_codes.cpp` `legacy_rest_*` columns). The admin
API error vocabulary is therefore the as-built command codes -
notably an invalid field is **`invalid_request`** (not `validation_error`),
`not_found`, `slug_conflict`, `reserved_slug`, `invalid_url`, `invalid_slug`,
`not_authorized`, `unsupported`, `busy`, `repository`, `internal_error` - **plus
four transport-only codes** the admin transport produces before any command
runs: `not_authenticated` (`401`; also the answer to a refused `Host`/`Origin`,
so a rebinding probe learns nothing), `csrf_failed` (`403`),
`unsupported_media_type` (`415`; a mutating request without
`Content-Type: application/json`, checked after the session and before CSRF),
and `rate_limited` (`429`; login throttle). The body is the
existing `{"error":{"code","message",...}}`; `request_id` is propagated by the
existing response helpers. The plan's `validation_error` vocabulary is replaced
by this table.

**List routes are declared, not coded (amended 2026-12-02, Task 02.0).** Every
admin list route is registered as an `AdminListRoute` descriptor
(`include/url_shortener/admin/http/admin_list_route.hpp`): method, path,
command, `sort_by` allowlist, the filters it accepts with the command argument
each maps to (several filters may fold into one argument, in which case they
are mutually exclusive), and whether it takes the time-range parameters. A
route accepts exactly: `page`, `page_size`, `sort_by`, `sort_direction`, its
declared filters, and `from`/`to`/`bucket`/`timezone` only if it declares a
time range. Any other parameter name - unknown, duplicated, or a
shared-vocabulary filter the route does not declare - is `400
invalid_request`. The adapter holds no per-command logic (contract C1); tasks
03.0-08.0 add descriptors, not adapter code.

**List routes are rate limited per session.** After authentication and before
any parsing or command work, each list request counts against a per-session
budget (`--admin-list-rate-limit`, default 120; `0` disables;
`--admin-list-rate-window-seconds`, default 60). Over budget is `429
rate_limited` in the common envelope and no command runs. The key is the
session id, never the peer address, because all loopback clients share one.

**Path-template and mutation routes are declared, not coded (amended 2026-12-02,
Task 04.0).** Task 04.0 adds two declarative route kinds that later Tasks reuse.
A **template** route has a single `{slug}` path segment: the matcher splits the
path on `/`, matches literal segments exactly, captures `{slug}`, percent-decodes
it **once**, rejects any segment containing `/`, `\`, `%` (surviving), NUL, a
control byte, or a `.`/`..` dot-segment, then enforces `isValidSlug`
**before** dispatch (else `400 invalid_request`, never a `404`-probe); exact
routes win over templates, and each path shape has a method allowlist (a wrong
method on a known shape is `405` with `Allow`). A **mutation** route (`PATCH`/
`POST`) parses a size-capped JSON object with the sanctioned scanner, selects the
command from a declarative discriminator (`{"enabled":bool}` alone →
`link.enable`/`link.disable`; any other member → `link.update`), forwards body
members as args (unknown ones rejected by the command's ArgSpec, not dropped by
the transport), and refuses a body that overrides the path `slug`. Mutation
requests count against a **separate, smaller** per-session budget
(`--admin-mutation-rate-limit`, default 30; `--admin-mutation-rate-window-seconds`,
default 60; `0` disables), keyed on the session id, so a read-heavy page cannot
starve an operator's disable action and a flood of denied mutations cannot grow
`admin_audit_log` at request rate. Authorization stays the registry's
(`Permission::write`); CSRF/Content-Type/Origin come from `AdminSessionMiddleware`.

**Identity routes: the `{id}` token kind, the identity rate budget, and
values-free read auditing (amended 2026-12-03, Task 05.0).** The template
matcher is generalized into a **token-kind → validator** table so a template
segment can be a `{slug}` (validated by `isValidSlug`) or a new `{id}`
(validated by `isValidIdentityId`: lowercase hex, exactly 32 chars,
`^[0-9a-f]{32}$`), each decoded **once** with the same hostile-segment rejection
(encoded separator / NUL / control / dot-segment / over-length → `400
invalid_request` before dispatch). Task 05.0 builds this table and the `{id}`
kind in subtask 01; Task 07.0's `{username}` kind reuses it with no matcher
change. A `relation` is a **fixed literal sub-path** (one declared route per
`events`/`fingerprints`/`ips`/`regenerations`/`visitors`), never a captured
variable; an unknown relation matches no route (`404`), GET-only otherwise
`405` + `Allow`. Identity list/get/related routes use a **separate, smaller**
per-session budget than generic reads (`--admin-identity-rate-limit`, default
30; `--admin-identity-rate-window-seconds`, default 60; `0` disables), keyed on
the session id; over budget is `429 rate_limited` with no command run. Every
identity read — success or `not_authorized` — emits at most one bounded,
values-free `admin_audit_log` row per (session, command) per window (section 8;
`PersistentAuditSink::recordTransportEventBounded`), carrying action /
`target_type` / surrogate `target_id` / result / `source_ip_hash` / `request_id`
and never a hash value, a filter value, or a result body.

### 8. Audit: one trail

A single queryable trail, `admin_audit_log`, is fed by two writers and read by
one command - **no third bespoke `AuditLogger`**:

1. **Command audits.** The admin runtime installs a persistent
   `commands::IAuditSink` implementation, `admin::PersistentAuditSink`, in place
   of the default `LoggerAuditSink`. The registry already emits one
   `AuditRecord` per mutating command (contract C6/C7), so every `user.*`,
   admin `link.disable`/`update`, and `export.*` attempt is audited with no extra
   call sites. `AdminAuditRecord` maps `AuditRecord{principal->console_user,
   transport, command->action, target->target_id, outcome->result}`; command
   rows have null `source_ip_hash`/`request_id`/`target_type` (the command layer
   does not carry them and must not carry arg values).
2. **Transport auth/denial events.** `AdminAuthService`/`AdminSessionMiddleware`
   write `login.success`/`login.failure`/`logout`/`permission_denied` rows with
   a populated `source_ip_hash` (HMAC of the peer, never raw) and `request_id`.

`auth_audit_log` remains the `AuthBrokerService`'s internal broker log and is not
changed; `audit.list` reads **only** `admin_audit_log`. The command-layer
`AuditRecord` contract is **not** modified (every other transport shares it), so
there is no cross-transport contract change - the richer admin fields live only
in `AdminAuditRecord`/the table. Secrets and argument values never appear in
either trail (contract C6).

**Command rows name the fields, never the values (amended 2026-12-02, Task
04.0).** A console route maps to exactly one command, so a disable and a tag
edit are both `link.update`. To keep the trail meaningful, every audited
mutating command records the sorted NAMES of the arguments it was given
(top-level only, excluding the addressing argument) - for example
`{"fields":["enabled"]}` in `admin_audit_log.metadata_json`. Names are derived
in the registry from the validated argument set and carried on the audit
record as a dedicated field; sinks never receive argument values. The
public-runtime logger sink reports the same names.

> **Amended 2026-12-03, Task 07.0 (T-192/T-193/T-194/T-198/T-203).**
> - **Read permission.** `audit.list` requires an **Admin** session
>   (`Permission::manage_users`), not `read`: the trail is the console's
>   auth-adjacent security-operations log, so a read-only session cannot read it.
> - **Read projection.** The `AuditView` returned to the console carries
>   `occurred_at, console_user, transport, action, target_type?, target_id?,
>   result, request_id?, fields` (names only) and `source` as **presence only** -
>   never the raw or truncated `source_ip_hash`, which stays server-side.
> - **`user.*` rows.** `target_id` is the user's **opaque id** (not the
>   username); the addressing arg `username` is excluded from
>   `metadata_json.fields` (the registry's `audit_field_names` exclusion extends
>   from `slug`/`id` to `username`).
> - **Audit-of-audit.** A successful `audit.list` records one **bounded,
>   values-free** `audit.read` row per session per window (via
>   `PersistentAuditSink::recordTransportEventBounded`).
> - **Retention.** Deletion is the only mutation on the otherwise append-only
>   trail, so it is **time-only, operator-uninfluenced**, and off the command
>   path: a bounded `deleteOlderThan(cutoff, batch)` on `IAdminAuditRepository`
>   (and a parallel one added to the broker's `AuthAuditLogRepository`, closing
>   its unbounded growth) is run by `admin::AdminAuditRetentionJob` with an
>   injected clock, its own connection, bounded batches, and one summary row per
>   trail per pass (count + cutoff only). `--admin-audit-retention-days` defaults
>   365 with a hard **floor of 30**; `<= 0`/`< 30` is refused at startup (no
>   "delete everything", no future cutoff). `auth_audit_log` is otherwise still
>   unchanged and is never read by `audit.list`.

### 9. Settings

Settings are a **read-only** display backed by the existing `system.info`
command (consistent with ADR 0003 D13: `ServerConfig` has no runtime-mutation
path). No `settings.set` command, no `settings:write` permission. `GET
/admin/api/v1/settings` maps to `system.info`, which already emits only
allowlisted non-secret fields (never TLS paths, DSNs, or
`analytics_client_hash_salt`). The SettingsPage is wired in Task 08.0 (privacy
settings display) over `system.info`.

### 10. Fingerprinting and public tracking

**Provider boundary.** `fingerprint::IFingerprintProvider` with
`FingerprintProProvider` (production), `ThumbmarkProvider` (single local/dev
fallback), and `NoopFingerprintProvider` (tests/minimal). `FingerprintJsOss` is
**dropped**. Provider-specific JSON never escapes `FingerprintNormalizer`, which
yields `ClientFingerprintEnvelope`/`FingerprintSignals` (contract C1).
`SuspicionAnalyzer` (deterministic, config-thresholded) + `RiskScore` turn an
envelope + local history into `risk_score`/`risk_level`/`risk_reasons[]`.

**Fingerprint Pro verification seam.** There is no outbound HTTP client and no
JSON library in the codebase. The minimal seam is an injected client interface
`fingerprint::IFingerprintProClient` with a single method that takes a
request-id/token and returns a normalized verification result or an error
(`bool` + `*error`). The shipped implementation is a **fixture-backed fake**
(`FixtureFingerprintProClient`) driving tests from
`tests/fixtures/fingerprints/`; a real `HttpFingerprintProClient` is a future
seam, **off by default**. Provider-specific parsing uses only
`core/utils.hpp`/`commands/json_scan.hpp` inside `FingerprintNormalizer`.

**Config (ServerConfig/CLI/env; the `fingerprinting:` YAML block and `mode:
fast_redirect|enhanced_analytics|disabled` are dropped):**

| Flag | Env | Default | Meaning |
|---|---|---|---|
| `--fingerprint-tracking-enabled` | - | `false` | Enables the public tracking endpoints. |
| `--fingerprint-provider` | - | `noop` | `noop`\|`thumbmark`\|`fingerprint_pro`. |
| - | `URL_SHORTENER_FINGERPRINT_PRO_API_KEY` | unset | Fingerprint Pro API key. **Secret**; never logged, never in `system.info`. |
| `--fingerprint-risk-medium` / `-high` / `-critical` | - | `25` / `50` / `75` | Risk-level thresholds. |
| `--fingerprint-tracking-rate-limit` / `-window-seconds` | - | `60` / `60` | Per-peer ingest throttle. |

**Public tracking ingest.** Endpoints live on the **public** listener (the
tracker runs in end-user browsers, not loopback), as a dedicated family
`POST /api/v1/tracking/fingerprint` and `POST /api/v1/tracking/redirect-beacon`,
registered in the public `RouteRegistry`. They are **dedicated handlers, not
registry commands** (so they are never exposed via `/api/v1/commands`), following
the same "outside the registry" precedent as redirects/observability. Path
justification against "new endpoints target `/api/v1/links`": tracking is neither
a link resource nor an admin surface - it is an unauthenticated public ingest, a
distinct resource family. The handlers: require `--fingerprint-tracking-enabled`
(else answer like an unmatched route); enforce `Content-Type: application/json`;
cap the body at `max_request_body_bytes`; rate-limit per peer via the ingest
limiter (reusing the `apply_create_throttle` pattern); reject stale timestamps;
never reflect raw input in errors; normalize + score + persist via
`ITrackingEventRepository`. They are **best-effort and cannot affect redirects**:
the redirect fast path (`GET /{slug}`, `/r/{slug}`) is untouched, and
`commands__80_redirect_isolation_test` stays green. The `enhanced_analytics`
redirect interstitial is dropped (ruling 3).

> **Amended 2026-12-04, Task 06.0 (tracking write-path ruling).** Task 05.0 as
> built placed the identity/tracking tables in the admin auth database
> (`<admin-data-dir>/admin_auth.db`, `0600`, owned by `AdminAuthStore`, opened
> and schema-bootstrapped by `SqlIdentitySchema::Bootstrap` only when
> `--admin-enabled`), yet the tracking writer is fed by **public-side** redirect
> traffic. This settles how rows are written (the open point left by the
> 2026-12-04 status note). The tables **stay** where Task 05.0 put them — no
> move, no new store — and the public listener's request path **never** opens,
> reads, or writes that file.
> - **A dedicated off-thread write pipeline, mirroring the analytics pipeline.**
>   Task 06.0 adds a `tracking::BoundedTrackingQueue` + `tracking::TrackingIngestWorker`
>   modelled on `BoundedClickEventQueue` + `AnalyticsWorker` (mutex + `std::deque`,
>   drop-on-overflow; one dedicated `std::thread`). It is a **separate** worker,
>   **not** the existing `AnalyticsWorker`: the click-event pipeline writes
>   `click_events` through `IClickEventRepository` (a different store and the one
>   analytics thread boundary), and coupling the identity upserts + the admin-DB
>   connection + the identity salt into it would entangle the two and widen the
>   `commands__80` isolation surface. The pipeline enqueues a **self-contained**
>   `TrackingIngestItem` value (never a view into the request buffer, exactly like
>   `ClickEvent`).
> - **The public handler touches no database.** `POST /api/v1/tracking/*` handlers
>   validate (Content-Type, body cap, slug grammar, provider, timestamp freshness),
>   per-peer rate-limit, build the `TrackingIngestItem`, and `TryEnqueue` it
>   (drop-on-overflow). They hold only the queue reference and `ServerConfig` — no
>   repository, no SOCI session — so the public request path never opens or
>   touches `admin_auth.db`. Enqueue failure/overflow is silent.
> - **The worker owns the write connection.** `TrackingIngestWorker` runs on its
>   own thread, off the public `io_context`, and owns the write path: it normalizes
>   (`FingerprintNormalizer`), scores (`SuspicionAnalyzer`/`RiskScore`), coarsens +
>   hashes (`analytics::IdentityHasher`), and writes through the Task 05.0 ports
>   (`IVisitorProfileRepository::Upsert`/`BumpCounters`,
>   `IFingerprintRepository::Upsert`/`AppendSignal`/`RecordRegeneration`,
>   `IIpAddressRepository::Upsert`, `ITrackingEventRepository::Insert`). It best-
>   effort resolves `link_id`/slug existence against the public link store on its
>   own thread and drops events for a slug that does not resolve (no identity-graph
>   pollution); the link-store lookup is the public backend, never `admin_auth.db`.
> - **SQLite concurrency: single-writer + busy_timeout, no WAL.** The worker opens
>   its **own** SOCI session to the same `admin_auth.db` path (the established
>   per-consumer convention — the auth store, audit repo, analytics repo, the three
>   identity repos, and both retention jobs each hold their own connection) and
>   sets `PRAGMA busy_timeout`. SQLite's single-writer lock serializes the worker,
>   the retention jobs, and admin command writes; because every one of those is a
>   **background or admin-thread** writer and the worker is a single thread, a
>   busy-timeout wait never reaches a public request thread. WAL is **not** required
>   or enabled (it would be a cross-cutting change to a file owned by
>   `AdminAuthStore`); it is an optional future optimisation, out of scope here.
> - **Admin disabled ⇒ tracking off (not fatal).** The identity store exists only
>   when `--admin-enabled`. Enabling `--fingerprint-tracking-enabled` **without**
>   `--admin-enabled` **forces tracking off** with a clear startup log line
>   explaining why; the public server still starts (tracking is a best-effort
>   add-on, not a reason to refuse a redirect service). The tracking endpoints then
>   answer like an unmatched route and the worker is never constructed. The salt
>   requirement is already fatal in admin mode (`--admin-enabled` refuses the
>   default/empty `URL_SHORTENER_ANALYTICS_HASH_SALT` at startup), so a tracking
>   writer in admin mode always has a usable salt; as belt-and-suspenders (T-177)
>   the worker additionally refuses to construct — tracking forced off with a
>   message — if `IdentityHasher::usable()` is somehow `false`. The salt value is
>   never logged in either message.
> - **In-memory composition.** The worker depends on the ports, not the concrete
>   SQL adapters, so a test/in-memory composition wires it over the in-memory
>   identity repositories (no connection, no `busy_timeout`; the adapter's own mutex
>   serializes writes). The running server's admin store is always SQLite regardless
>   of the public link backend, so this path is exercised only by tests.
> - **`tracking.available` gains the enabled conjunct (ruling 7).** Task 06.0 owns
>   ANDing `--fingerprint-tracking-enabled` into the availability signal:
>   `tracking.available = tracking-enabled AND IAdminAnalyticsRepository::isTrackingAvailable`
>   (the existing cheap indexed `EXISTS` over `tracking_event`). The conjunct is
>   applied in `AdminAnalyticsService` (which already serializes `tracking.available`
>   and can read the config flag); the repository probe is unchanged.
>
> **Addendum 2026-12-04 (D3 tracker deployment; D5 write-contention bounds).**
> - **D3 — the `web/tracker/` bundle is built and tested but NOT deployed this
>   milestone.** The server serves no tracker asset and no public HTML page embeds
>   it; the earlier statement that the tracker is served "under the console's strict
>   CSP" is withdrawn (the console is the loopback admin SPA anonymous visitors
>   never load, and with the interstitial dropped there is no public host page).
>   Identity data arrives only when an operator embeds the bundle on a first-party
>   page of their own, which must set the CSP
>   `default-src 'none'; script-src 'self'; connect-src 'self'`.
> - **D5 — the write-contention bounds are pinned, not merely argued.** The worker
>   drains in bounded batches (default **32**) at a bounded rate (drain interval
>   **500 ms**, `<= 64 rows/s`) with a deliberately short `busy_timeout` (**250
>   ms**) and a single bounded retry, so under a tracking flood it yields the
>   single-writer lock and drops rather than starving admin login / session /
>   `admin_audit_log` writes on the shared `admin_auth.db`. A **required**
>   integration test asserts admin login succeeds and its audit row persists while
>   the tracking queue is saturated. The full canonical bounds table lives in Task
>   06.0 subtask 06.

### 11. Privacy / masking matrix (after ruling 3)

`admin::MaskingService` + `admin::PrivacyPolicy` (services, not commands) are the
single place masking lives; every admin command handler routes sensitive fields
through them before serialization. After ruling 3 the matrix collapses:

| Field | Every role (Admin and read-only) |
|---|---|
| IP | coarse display network only (`ip_coarse`, IPv4 `/24` / IPv6 `/48`); **no full IP and no `ip_hash` in any response** for any role (`ips:read_full` dropped; the HMAC `ip_hash` is a server-side join key — amended 2026-12-03, Task 05.0). |
| Raw fingerprint components (canvas/audio/font/WebGL) | never stored, never returned. |
| Fingerprint / visitor identifiers | **opaque per-table surrogate ids only** (lowercase 32-hex); the stored HMAC hashes (`fingerprint_hash`/`visitor_id_hash`) stay server-side and never appear in a response, error, log, audit row, or URL — amended 2026-12-03, Task 05.0. |
| Masked-out fields | **absent** from JSON (not `null`), so their existence is not leaked. |

Exports apply the **same** `MaskingService` as the live API (no export-only
masking path); raw-event export (`export.events`) is Admin-only
(`permission_for ->write`) and still masked. Every export request/completion is a
mutating/job command and so is audited through the one trail (section 8).

> **Amended 2026-12-02, Task 04.0 (T-159).** The per-link recent-events
> projection (`analytics.link_events`, section 7) **omits `client_id_hash`** for
> every role — the field is **absent** from the JSON, not `null`. A stable
> per-visitor HMAC would let a read-only session correlate one visitor across
> links (contract C5), the capability reserved for the typed, masked `visitor.*`
> commands (Task 05.0). The projection carries only `event_id`, `occurred_at`,
> `status_code`, `domain`, `referrer`, `user_agent`; `referrer`/`user_agent`/
> `domain` are attacker-controlled, length-capped, and rendered as text.

> **Amended 2026-12-03, Task 05.0 (T-168).** Every identity response carries
> **only the opaque per-table surrogate `id`** (lowercase 32-hex) as its
> cross-reference identifier; the stored HMAC join keys (`visitor_id_hash`,
> `fingerprint_hash`, `ip_hash`, `client_id_hash`) stay server-side and never
> appear in any response, error, log, audit row, or URL. IP display is the
> coarse network (`ip_coarse`), never `ip_hash`. **This supersedes the
> `visitor_id_hash` field in the as-built `analytics.link_visitors` item shape**
> (`storage::VisitorSummary`, documented in Task 04.0 for later): Task 05.0's
> coder renames it to a surrogate `visitor_id` and drops the hash. Because the
> per-link visitors list (`analytics.link_visitors`) is a visitor **traversal**,
> it becomes **Admin-only** too — a read-only caller gets `not_authorized` (not
> an empty page with `tracking{available}`); the per-link page shows a read-only
> user only the aggregate unique-visitor count already carried on the per-link
> summary. (Raising `analytics.link_visitors` to Admin is a change to Task 04.0's
> as-built command/route; see the Task 05.0 return for the follow-up.)

**Referrers are stored and shown as origins only (amended 2026-12-02, Task
04.0).** `ClickEventSanitizer::ReduceReferrer` keeps `scheme://host[:port]`
for `http`/`https` referrers and drops everything else - userinfo, path,
query, fragment, and any referrer that is not an absolute http(s) URL. Paths
are not kept because they can carry secrets (password-reset links, signed
URLs). The rule runs at ingest and again on every output surface, so rows
stored earlier are reduced on read; an empty referrer means "direct / none".
`client_id_hash` is never returned by an admin console route: a stable
per-visitor HMAC would let a read-only user follow one visitor across links.
Control characters are stripped from `referrer`, `user_agent` and `domain`.

**Link view and lifecycle points pinned in Task 04.0.** The shared link view
always carries `expires_at` (RFC 3339 UTC or `null`). `link.update`,
`link.enable` and `link.disable` on a soft-deleted link answer
`slug_conflict` (`409`). An update never changes stored redirect statistics,
and `link.get`, `link.list` and `analytics.links` report the same lifetime
figures (stored counters plus the pending write-behind overlay).

> **Addendum 2026-12-05, Task 08.0 (exports/privacy rulings D1-D5).** The Task
> 08.0 threat model
> (`docs/security/0002-08.0-exports-privacy-permissions-threat-model.md`,
> T-219..T-233) refines §6/§7/§8/§9/§11 for the export surface. The five owner
> rulings (status.md, 2026-12-05) are binding:
> - **D1 (refines §6/§7, "file vs inline to the handler").** All admin exports
>   are **inline only**: the admin runtime does not carry the `allow_paths`
>   capability, so `export.*`/`link.export` over the admin transport refuse a
>   `path` argument and the job result always carries inline `data` (≤ the 1 MiB
>   `kMaxInlineExportBytes` cap), never a server-written file. No `GET`
>   export-download route is added this milestone; the SPA saves the inline
>   result as a client-side Blob.
> - **D2 (refines §6, `export.events` `slug?`).** A slug-less `export.events`
>   dump is allowed, bounded by the 366-day range cap and a 50 000-row cap, and
>   carries no stable per-visitor key — `client_id_hash` is never exported.
> - **D3 (refines §7, `GET /exports/{id}` -> `job.get`).** Export-result
>   retrieval is **not** a plain `job.get` (which is `read`). Because `JobRecord`
>   carries no owner/permission and must stay a cross-transport contract, the
>   admin transport keeps an `ExportJobRegistry` side table recording each export
>   job's `{required_permission, owner_session_id, owner_principal}` at submit;
>   `GET /admin/api/v1/exports/{id}` re-checks both (raw-event results require
>   `write`; a session reads only its own jobs) before returning the body. An id
>   the admin transport did not create is `not_found`.
> - **D4 (refines §8 / contract C7's "request and completion").** Submit is
>   audited by `PersistentAuditSink` automatically (names only). In addition the
>   `export.*` job body writes a values-free completion row (`<command>.completed`,
>   `rows` + outcome) and failure row (`<command>.failed`, error code), and
>   `GET /exports/{id}` writes a values-free retrieval row (`export.result.read`,
>   bounded per session/window). No arg values, row content, or secrets reach the
>   trail.
> - **D5 (refines §9).** `system.info` did **not** already emit retention/masking/
>   provider facts; it is extended with an allowlisted, non-secret `privacy`
>   sub-object (`identity_retention_days`, `audit_retention_days`,
>   `coarse_ip_granularity`, `fingerprint_provider`, `tracking_enabled`,
>   `masking`), normalized against the allowlist like the backend fields and
>   guarded by a secret-scan assertion. The salt, Fingerprint Pro API key, admin
>   CSRF key, DSNs, TLS key paths, admin-data-dir and bind addresses are never
>   emitted. Settings stays read-only (no `settings.set`).
> - **Masking single path (T-222).** Exports reuse the live command projection:
>   `export.events` serializes only through `MaskingService::clickEventColumns`
>   (the `analytics.link_events` column set, no `client_id_hash`/`*_hash`) and
>   `export.analytics` through the `analytics.overview` aggregate serializer.

### 12. Data model

New tables are hash-only. Shipped as two migrations in each SQL tree -
`007_admin_identity.*` (identity + tracking link) and `006_admin_audit_log.*` -
under `src/storage/sql/migrations/` (SQLite/shared; next free numbers after
`005_auth_tables`) and `db/migrations/postgres/` (next free after
`005_index_links_id`, with matching `.up.sql`/`.down.sql`).

| Table | Key columns (hash-only) | Indexes |
|---|---|---|
| `visitor_profile` | `id`, `primary_fingerprint_id`, `first_seen_at`, `last_seen_at`, `redirect_count`, `known_fingerprint_count`, `known_ip_count`, `regeneration_attempt_count`, `current_risk_score`, `current_risk_level` | `(last_seen_at)`, `(current_risk_level,last_seen_at)` |
| `fingerprint` | `id`, `visitor_profile_id`, `provider`, `fingerprint_hash`(HMAC), `visitor_id_hash`, `confidence`, `first_seen_at`, `last_seen_at`, `redirect_count`, `current_risk_score`, `current_risk_level` | `(fingerprint_hash)` unique, `(visitor_profile_id)` |
| `fingerprint_signal` | `id`, `fingerprint_id`, `signal_name`(allowlisted — amended 2026-12-03, Task 05.0), `signal_value_bounded`, `created_at` | `(fingerprint_id)` |
| `fingerprint_regeneration_event` | `id`, `visitor_profile_id`, `fingerprint_id`, `occurred_at` | `(visitor_profile_id,occurred_at)` |
| `ip_address` | `id`, `ip_hash`(HMAC) unique, `ip_coarse`(coarse display network: IPv4 `/24`, IPv6 `/48` — amended 2026-12-03, Task 05.0), `first_seen_at`, `last_seen_at`, `redirect_count`, `current_risk_score`, `current_risk_level` | `(ip_hash)` unique, `(last_seen_at)` |
| `tracking_event` | `id`, `slug`, `link_id`, `visitor_profile_id`, `fingerprint_id`, `ip_id`, `risk_score`, `risk_level`, `referrer_bounded`, `occurred_at` | `(slug,occurred_at)`, `(visitor_profile_id,occurred_at)`, `(fingerprint_id,occurred_at)`, `(ip_id,occurred_at)`, `(risk_level,occurred_at)` |
| `admin_audit_log` | `id`, `occurred_at`, `console_user`, `transport`, `action`, `target_type`, `target_id`, `source_ip_hash`, `result`, `request_id`, `metadata_json` | `(occurred_at)`, `(console_user)`, `(action)` |

No parallel `redirect_event` table: `click_events` stays the authoritative,
hot-path redirect record (written only by the analytics worker); `tracking_event`
is the identity/risk join written **only** by the public tracking handler, so the
redirect path is untouched (ruling 3). Analytics read queries join
`click_events` (counts) with `tracking_event`/identity tables (distinct
visitors/ips/fingerprints, risk).

**Repositories** (ports-and-adapters, `bool` + `*error`, in-memory + SQL, shared
contract suites under `tests/contract/`): `IVisitorProfileRepository`,
`IFingerprintRepository`, `IIpAddressRepository`, `ITrackingEventRepository`
(write from tracking + read for explorer/analytics), `IAdminAuditRepository`,
`IAdminAnalyticsRepository` (the referrer/unique-count/overview reads that are
not on the hot-path `IClickEventRepository`). The hot-path
`IClickEventRepository` is **not** modified (no new port methods on the redirect
path).

**`db.*` allowlist.** All seven new tables are **explicitly OUT** of the
`db.tables`/`db.rows` allowlist (which stays `links`, `click_events`, `jobs`):
they hold HMAC hashes and auth-adjacent data, which ADR 0003 rule 7 forbids the
generic DB browser from exposing. They are reachable only through the typed,
masked `visitor.*`/`fingerprint.*`/`ip.*`/`audit.*` commands.

**Tracking availability is explicit (amended 2026-12-02, Task 03.0).**
`analytics.overview` carries `tracking: {available: bool}`. It is `false`
while no identity/tracking data is collected (always, until Tasks 05.0/06.0
land), and the value comes from `IAdminAnalyticsRepository`, not from a
constant. Consoles show the tracking-fed totals and the suspicious series as
"not collected yet" when it is `false`; they must not infer that from zeros.
Other points pinned in Task 03.0: `from`/`to` above 4,000,000,000 are
`400 invalid_request`; `slug`/`link_id` follow the link grammar and a
well-formed unknown slug returns the zero state with `200`; `series.redirects`
is zero-filled by the server; week buckets sit on the Unix-epoch grid and so
start on Thursday 00:00 UTC; the per-session read-rate limit of section 7
covers object routes as well as list routes.

**Analytics totals derivation** (`analytics.overview.totals`): `redirects`,
`successful_redirects`, `failed_redirects` from `IClickEventRepository::GetAggregateStats`
(existing); `active_url_pairs` from a link-metadata count (`link.list
status=active total`); `unique_visitor_profiles`, `unique_fingerprints`,
`unique_ips` from distinct counts over `tracking_event`/identity tables
(`IAdminAnalyticsRepository`), reading `0` until the tracking endpoint populates
them; `suspicious_events`/`bot_events` from `tracking_event.risk_level` +
`fingerprint_signal`, `0` until populated. `tampering_events` and
`fingerprint_regeneration_attempts` are sourced from `fingerprint_signal` /
`fingerprint_regeneration_event` (`0` until populated). Time buckets are
`hour|day|week` with the existing 366-day cap; `minute` is dropped.

**Retention** (configurable, not hard-coded): `tracking_event`,
`fingerprint_signal`, `fingerprint_regeneration_event` default 90 days;
`admin_audit_log` default 365 days; cleanup reuses the `RetentionCleanupJob`
pattern. Identity summaries (`visitor_profile`/`fingerprint`/`ip_address`) are
retained while referenced.

> **Amended 2026-12-03, Task 05.0 (T-175/T-176/T-179/T-180 + rulings 2-5,
> 10-11).** The schema-owner facts the identity code builds on:
> - **Surrogate id.** Every `id` column is an opaque, random (not hash-derived)
>   surrogate: lowercase hex, exactly 32 chars (`^[0-9a-f]{32}$`). It is the only
>   identifier any response emits (§11); the `*_hash` columns are server-side
>   join keys and never leave the server.
> - **Identity key derivation (no new secret).** The three identity hashes use
>   **domain-separated** HMAC subkeys derived from the existing analytics hash
>   salt (`URL_SHORTENER_ANALYTICS_HASH_SALT`): per-kind subkeys from labels
>   `urlshortener/identity/visitor/v1`, `urlshortener/identity/fingerprint/v1`,
>   `urlshortener/identity/ip/v1`. `ip_hash` is the HMAC of the **coarse** value,
>   so a salt leak reveals at most the `/24`/`/48`. The default/empty salt is
>   refused wherever an identity hash is computed (admin mode already refuses it;
>   Task 06.0's public tracking writer must refuse to enable too). Rotating the
>   salt starts a new hash generation (old rows orphaned, aged out by retention);
>   no re-keying this milestone.
> - **IP coarsening.** IPv4 → `/24`, IPv6 → `/48`; IPv4-mapped IPv6 unwrapped to
>   IPv4 then `/24`; loopback/private coarsened by the same rule (no exemption);
>   no raw address stored anywhere.
> - **Fingerprint signals.** `fingerprint_signal.signal_name` is a fixed
>   allowlist (`browser_family`, `browser_major_version`, `os_family`,
>   `device_class`, `confidence`, `bot`, `incognito`, `vpn`, `proxy`, `tor`,
>   `relay`, `datacenter`, `tampering`, `tampering_confidence`, `anomaly_score`,
>   `anti_detect_browser`, `virtual_machine`, `developer_tools`) with a
>   length-bounded value; **no free-form component blob** (raw canvas/audio/font/
>   WebGL hash or provider raw JSON) is ever persisted.
> - **`db.*` forbidden names.** The six identity/tracking table names are added to
>   `k_forbidden_names` (defense-in-depth backstop), and no identity
>   `ITableSource` is ever registered; the allowlist stays `links`/`click_events`/
>   `jobs`.
> - **Migration `007`.** Idempotent (`IF NOT EXISTS`), applied atomically per
>   dialect (rollback on partial failure); SQLite has no file-based runner, so one
>   owner (`SqlIdentitySchema::Bootstrap`) applies the whole DDL once, with the
>   `007_admin_identity.sql` file as the normative reference (mirroring
>   `SqlAdminAuditRepository::Bootstrap`); any new SQLite file is `0600`.
> - **Retention ownership.** **Task 05.0 owns** the time-based cleanup for the
>   tables it creates (`tracking_event`/`fingerprint_signal`/
>   `fingerprint_regeneration_event`) via `IdentityRetentionJob`
>   (`--admin-identity-retention-days`, default `90`, floor `7`; a value below the
>   floor or that would delete everything is refused at startup; injected clock,
>   bounded batches, never blocks a request, one summary audit row per pass).
>   **No per-subject purge command** ships this milestone — retention expiry is
>   the erasure mechanism (documented limitation).
> - **Availability + derived counts.** `isTrackingAvailable` = tracking enabled
>   AND ≥1 `tracking_event` row via a cheap indexed `EXISTS` (not `COUNT(*)`, not
>   schema presence); counts are **exact** (no small-cohort/k-anonymity
>   suppression — owner ruling, diverging from the threat model's T-173
>   recommendation). `current_risk_*`/`*_count`/signal values are written only by
>   Task 06.0 and are never settable through any command argument.

### 13. Code layout and tests

- Backend admin code under `src/admin/` (snake_case files; **no**
  `controllers/` holding business logic): `src/admin/http/` (`admin_router_builder`,
  `admin_session_middleware`, `admin_csrf`, `admin_static_assets`,
  `admin_auth_endpoints`, `admin_command_endpoints`), `src/admin/service/`
  (`admin_auth_service`, `admin_analytics_service`, `masking_service`,
  `privacy_policy`, `export_policy`), `src/admin/commands/` (admin descriptors +
  handlers). Public headers under `include/url_shortener/admin/...`.
- Fingerprint/tracking under `src/fingerprint/` and `src/tracking/`; headers
  under `include/url_shortener/fingerprint/...` and `.../tracking/...`.
- Admin repositories under `src/storage/{inmemory,sql,sqlite,postgres}/...`
  implementing the new ports; migrations as section 12.
- Every `.cpp` listed in `sources.cmake`. C++17 only. Doxygen completeness and
  `.clang-tidy`/`.clang-format` conventions per CLAUDE.md.
- Tests: `tests/unit/admin/`, `tests/integration/admin/`, `tests/contract/admin/`
  (repository contract suites run against in-memory + SQL),
  `tests/unit/fingerprint/`, `tests/integration/tracking/`,
  `tests/fixtures/fingerprints/`. CTest target prefixes follow
  `register_labeled_cpp_tests`: `admin__<stem>`, `fingerprint__<stem>`,
  `tracking__<stem>`. Transport-agnostic admin command cases are added to the
  conformance corpus where applicable.
- Frontend at `web/admin/` (React + TypeScript + Vite + TanStack
  Router/Query/Table + ECharts + Tailwind, **npm**), and a minimal public
  tracker bundle at `web/tracker/` (ThumbmarkJS). The frontend build/tests
  (`vitest`, `playwright`) stay **decoupled** from CMake/CTest (their own npm
  scripts, run as separate CI jobs); there is no strong reason to couple a JS
  toolchain into the C++ build.

### As built

_Not yet built; this ADR is the design the Milestone 0002 implementation and the
spec-amendment pass follow. Deviations found during implementation amend this
ADR per the repo rule._

## Superseded spec promises

The following items from the 2026-09-21 plan/specs are **dropped or replaced**;
`plan.md` + this ADR are the authoritative sources, and the seven planned
supporting docs (`00-decision-record` … `06-security-privacy-permissions`) will
**not** be written (their content is absorbed here):

- `src/admin/controllers/*` holding business logic + bespoke per-endpoint error
  mapping -> replaced by services + thin route->command adapters
  (`src/admin/http/admin_command_endpoints`, pattern of `command_handlers.cpp` /
  `command_bridge.cpp`).
- `UrlPairsAdminRepository` -> dropped; URL-pair CRUD is `link.*` commands.
- `AdminCommandBridge` as a per-command mapping **layer** -> reduced to a query
  param <-> `args_builder` translation + the shared error envelope; it carries no
  per-command logic.
- `minute` analytics granularity -> dropped; `hour|day|week`, 366-day cap.
- `ips:read_full` full-IP permission and any full-IP surface -> dropped
  (ruling 3; all IP display is coarse/masked).
- `enhanced_analytics` redirect interstitial and
  `mode: fast_redirect|enhanced_analytics|disabled` -> dropped; the redirect
  fast path is untouched and fingerprints arrive only via the separate tracking
  endpoint.
- `FingerprintJsOssProvider` -> dropped; `ThumbmarkProvider` is the single
  fallback.
- Separate `AuditLogger` + `audit_log` as a third audit path -> replaced by
  `admin::PersistentAuditSink` (over the existing `commands::IAuditSink`) +
  `admin_audit_log`, read by `audit.list`.
- A parallel `redirect_event` table -> replaced by `click_events` (unchanged) +
  `tracking_event` join.
- `fingerprinting:` YAML app-config block -> replaced by `ServerConfig`
  CLI/env (no general app YAML).
- `settings:write` / `settings.set` -> dropped; Settings is read-only over
  `system.info`.
- `validation_error` admin error code -> `invalid_request` (as-built), plus the
  transport-only `not_authenticated`/`csrf_failed`/`unsupported_media_type`/
  `rate_limited`.
- `web/public-tracker/` as a separate bundle -> `web/tracker/` (single
  ThumbmarkJS tracker).

## Alternatives Considered

| Alternative | Pros | Cons | Reason rejected |
|---|---|---|---|
| Serve `/admin` from the public `0.0.0.0` listener with a path gate | No new acceptor | Puts an auth surface on the public port; risks `/admin` falling into the generic `/{path}` fallback; contradicts the local-only auth-broker rule | Ruling 2: a dedicated loopback admin listener is mandated. |
| Keep the spec's `src/admin/controllers/*` + `UrlPairsAdminRepository` | Matches the 2026-09-21 specs | A third copy of arg/error mapping; duplicates link CRUD already in `link.*`; drifts from the shipped command model | Ruling 1: registry commands + thin adapters. |
| Store full IP / raw fingerprint components behind a permission | Richer forensics | Persists PII; breaks the hash-only invariant; needs the redirect interstitial | Ruling 3: hashes/coarse only, no redirect change. |
| A second `CommandRegistry` dedicated to admin | Hard isolation of admin commands | Two builders violates contract C11; duplicate job-runner/audit wiring | Rejected: one builder (`build_command_runtime`) gains an admin option; admin commands are registered only into the admin runtime. |
| `auth.login`/`auth.logout` as generic registry commands | Uniform "everything is a command" | The command model has no secret side-channel; a raw token in `result_json` risks logging | Rejected for those two; they are transport auth endpoints over `AuthBrokerService` (a service, not a controller). `auth.me` stays a command. |
| **Chosen: loopback admin listener + registry commands + thin adapters + hash-only identity tables + one audit trail** | Honours all four rulings; reuses `AuthBrokerService`, `build_command_runtime`, `link.*`, `system.info`, `JobRunner`, `IAuditSink`; redirect path untouched | New listener + admin command surface + identity schema to build and test | Accepted. |

## Consequences

### Positive

- One registry, one builder, one job runner, one audit trail; admin behaviour is
  reachable over CLI/stdio/TUI for free where a command is transport-agnostic,
  and testable by the conformance corpus.
- The public listener gains **no** new authenticated surface; the admin surface
  is loopback-only and session+CSRF-gated.
- Hash-only identity tables and an untouched redirect fast path keep the PII and
  latency invariants intact.
- Reuses shipped code (`AuthBrokerService`, `FirstAdminBootstrap`,
  `UserManagementService`, `link.*`, `link.export` + `JobRunner`, `db.rows`,
  `system.info`, `GetAggregateStats`, `IAuditSink`) rather than new parallel
  machinery.

### Negative

- `build_command_runtime` grows an admin option and the admin runtime registers
  a sizeable new command set; the registry is larger.
- Login/logout being transport endpoints (not commands) is a documented
  exception to "everything is a command," justified by the no-secrets rule.
- A second acceptor and a React SPA build add surface and CI cost; the frontend
  toolchain is decoupled from CMake, so contributors need npm for the console.
- Seven new ports + their in-memory/SQL adapters + contract suites are a
  substantial build.

### Non-goals

- Changing the redirect fast path, the `db.*` allowlist, or the hot-path
  `IClickEventRepository`.
- Full/raw IP or raw fingerprint component storage or display; the
  `enhanced_analytics` interstitial; a live Fingerprint Pro HTTP client in this
  run.
- Runtime-mutable settings (`settings.set`); public self-registration; a
  fine-grained RBAC editor; real-time streaming dashboards.

## Validation / Rollout

Delivered across Milestone 0002 Tasks 01.0-09.0 (see the amended
[plan.md](/docs/roadmap/0002-admin_console/plan.md) dependency graph). The
spec-amendment pass rewrites the ~25 subtask specs against sections 1-13 above;
`status.md` records per-subtask dispositions. Gates: admin repository contract
suites (`tests/contract/admin/`) green on in-memory + SQLite + Postgres; a
`commands__80`-style isolation test proving the redirect path and the public
listener carry no admin/tracking coupling; conformance cases for the
transport-agnostic admin commands; a secret-scan pass confirming no raw
token/password/API-key/IP is logged or persisted.

## Links

- [Milestone 0002 plan](/docs/roadmap/0002-admin_console/plan.md)
- [Milestone 0002 status](/docs/roadmap/0002-admin_console/status.md)
- [ADR 0002 - Unified Command Model](/docs/adr/0002-unified-command-model.md)
- [ADR 0003 - TUI](/docs/adr/0003-tui-framework-and-architecture.md)
- [Command catalog](/docs/commands/README.md)
- [Adding a transport guide](/docs/commands/adding-a-transport.md)
