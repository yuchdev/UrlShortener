# Admin API Reference

Every `/admin/api/v1/*` route is a thin adapter: it parses query parameters or
the request body into a `CommandRegistry` call and renders the result through
the shared error envelope. No business logic lives in the route handlers.

The declarative routes are defined in `src/admin/http/admin_list_route.cpp`
and registered by `admin::AdminCommandEndpoints`; the three auth endpoints,
`GET /admin/api/v1/audit-log` and `GET /admin/api/v1/exports/{id}` are
dedicated handlers. `admin::AdminRouteRegistry` is a separate route-metadata
list (it currently omits the export and settings routes). Admin routes are
**not** included in `docs/api/README.md` (which covers the public listener
only).

For design rationale see [ADR 0004 §6-7](../adr/0004-admin-console-reconciliation.md).

## Authentication

Every `/admin/api/v1/*` route (except `POST /admin/api/v1/auth/login`) requires
a valid `admin_session` cookie, checked before the route is resolved, so an
anonymous request to any path under the prefix (existing or not) returns
`401 not_authenticated`. Mutating methods (`POST`, `PATCH`, `PUT`, `DELETE`)
additionally require `Content-Type: application/json` and an `X-CSRF-Token`
header; a missing or wrong token returns `403 csrf_failed`.

## Transport-only error codes

These codes are produced by the admin transport before any command runs:

| Code | HTTP | Trigger |
|---|---|---|
| `not_authenticated` | 401 | Missing/expired session, failed login, refused Host/Origin |
| `csrf_failed` | 403 | CSRF token missing or wrong on a mutating request |
| `unsupported_media_type` | 415 | Mutating request (login included) without `Content-Type: application/json` |
| `rate_limited` | 429 | Login throttle or per-session budget exceeded (per-session budgets add `Retry-After`) |
| `invalid_request` | 400 | Unknown or malformed query parameter, malformed `{id}`/`{slug}`/`{username}` path value, body that is not a JSON object, body over the route's 16 KiB cap |
| `not_found` | 404 | No such route (authenticated), unreadable export id |
| `method_not_allowed` | 405 | Known path, wrong method (with an `Allow` header) |
| `payload_too_large` | 413 | Request body over `--max-request-body-bytes` |
| `target_too_large` | 414 | Request target over `--max-request-target-length` |
| `busy` | 503 | Unhandled storage error (for example a locked database), login throttle bookkeeping unavailable, export completion audit row not yet written |

Command error codes follow the shared
`{"error":{"code","message","request_id"}}` envelope. See the "Error codes"
table in [docs/commands/README.md](../commands/README.md#error-codes). On the
admin HTTP surface the command code `invalid_field` is rendered as
`400 invalid_request`, `not_authorized` as `403`, `not_found` as `404`,
`slug_conflict` as `409` and `busy` as `503`.

## Transport auth endpoints

These endpoints are handled by the admin transport directly (not by the command
registry) because they carry session tokens that must not appear in
`CommandResult.result_json`.

| Method | Route | Behaviour |
|---|---|---|
| `POST` | `/admin/api/v1/auth/login` | Body `{"username","password"}`, `Content-Type: application/json` required (`415` otherwise). Returns `200 {"username","role","permissions[]","csrf_token"}` and sets the `admin_session` cookie on success; `401 not_authenticated` on any credential failure; `429 rate_limited` over the login budget; `503 busy` when the throttle cannot record the attempt (no credential check runs). Rate-limited per (peer, username) and per peer. Exempt from the session and CSRF requirements. |
| `POST` | `/admin/api/v1/auth/logout` | Revokes the session and clears the cookie. Requires CSRF. Returns `204`. |
| `GET` | `/admin/api/v1/auth/me` | Executes `auth.me`; augments the result with `csrf_token`. Returns `200 {"username","role","permissions[]","csrf_token"}`. |

## Admin command routes

The table below lists every declarative admin route with the backing command.
Permissions are the registry `Permission` values: `read` (Admin + read-only),
`write` (Admin only), `manage_users` (Admin only).

List routes take `page`, `page_size`, `sort_by` and `sort_direction` (the last
two only together, and only for the sort fields the route declares) plus the
route's own filters, and answer `{"items":[...],"total","page","page_size"}`.
Routes that accept a time range take `from`, `to` (UTC epoch seconds),
`bucket` (`hour`, `day`, `week`) and `timezone`. Any other query parameter is
`400 invalid_request`.

### Analytics

| Method | Route | Command | Perm |
|---|---|---|---|
| `GET` | `/admin/api/v1/analytics/overview` | `analytics.overview` | `read` |
| `GET` | `/admin/api/v1/analytics/links` | `analytics.links` | `read` |
| `GET` | `/admin/api/v1/analytics/links/{slug}` | `analytics.link` | `read` |
| `GET` | `/admin/api/v1/analytics/links/{slug}/timeseries` | `analytics.link_timeseries` | `read` |
| `GET` | `/admin/api/v1/analytics/links/{slug}/referrers` | `analytics.link_referrers` | `read` |
| `GET` | `/admin/api/v1/analytics/links/{slug}/visitors` | `analytics.link_visitors` | `write` (Admin-only) |
| `GET` | `/admin/api/v1/analytics/links/{slug}/events` | `analytics.link_events` | `read` |

### URL pairs

| Method | Route | Command | Perm |
|---|---|---|---|
| `GET` | `/admin/api/v1/url-pairs` | `link.list` | `read` |
| `GET` | `/admin/api/v1/url-pairs/{slug}` | `link.get` | `read` |
| `PATCH` | `/admin/api/v1/url-pairs/{slug}` | `link.update` | `write` |

`PATCH` always dispatches to `link.update`: the body members are forwarded
verbatim as the command's arguments (`enabled`, `expires_at`, `tags`,
`metadata`, `campaign`), so enabling or disabling a link is
`{"enabled":true|false}`. Any other member (for example `target_url`) is
refused with `400 invalid_request`.

On both `GET /admin/api/v1/url-pairs` and `GET /admin/api/v1/analytics/links`
the filter `status=all` or `status=deleted` raises the required permission to
`write` (Admin only).

### Identity explorer (Admin-only)

All identity routes require Admin (`write` permission). A read-only session
receives `not_authorized`, not an empty list.

| Method | Route | Command |
|---|---|---|
| `GET` | `/admin/api/v1/visitor-profiles` | `visitor.list` |
| `GET` | `/admin/api/v1/visitor-profiles/{id}` | `visitor.get` |
| `GET` | `/admin/api/v1/visitor-profiles/{id}/events` | `visitor.related` (relation=events) |
| `GET` | `/admin/api/v1/visitor-profiles/{id}/fingerprints` | `visitor.related` (relation=fingerprints) |
| `GET` | `/admin/api/v1/visitor-profiles/{id}/ips` | `visitor.related` (relation=ips) |
| `GET` | `/admin/api/v1/fingerprints` | `fingerprint.list` |
| `GET` | `/admin/api/v1/fingerprints/{id}` | `fingerprint.get` |
| `GET` | `/admin/api/v1/fingerprints/{id}/events` | `fingerprint.related` (relation=events) |
| `GET` | `/admin/api/v1/fingerprints/{id}/ips` | `fingerprint.related` (relation=ips) |
| `GET` | `/admin/api/v1/fingerprints/{id}/regenerations` | `fingerprint.related` (relation=regenerations) |
| `GET` | `/admin/api/v1/ips` | `ip.list` |
| `GET` | `/admin/api/v1/ips/{id}` | `ip.get` |
| `GET` | `/admin/api/v1/ips/{id}/events` | `ip.related` (relation=events) |
| `GET` | `/admin/api/v1/ips/{id}/fingerprints` | `ip.related` (relation=fingerprints) |
| `GET` | `/admin/api/v1/ips/{id}/visitors` | `ip.related` (relation=visitors) |

`{id}` path segments are validated as lowercase 32-hex surrogates
(`^[0-9a-f]{32}$`); anything else is `400 invalid_request`. Stored HMAC hashes
never appear in any response. These routes draw on the identity rate budget,
not the general read budget.

### Console users (Admin-only, `manage_users` permission)

| Method | Route | Command |
|---|---|---|
| `GET` | `/admin/api/v1/console-users` | `user.list` |
| `POST` | `/admin/api/v1/console-users` | `user.create` |
| `PATCH` | `/admin/api/v1/console-users/{username}` | `user.set_role` |
| `POST` | `/admin/api/v1/console-users/{username}/reset-password` | `user.reset_password` |
| `POST` | `/admin/api/v1/console-users/{username}/disable` | `user.disable` |
| `POST` | `/admin/api/v1/console-users/{username}/enable` | `user.enable` |

`user.*` commands are registered **only** in the admin runtime. They are not
reachable from the public API, `cmd`, `serve-stdio`, or the TUI.

### Audit log (Admin-only, `manage_users` permission)

| Method | Route | Command |
|---|---|---|
| `GET` | `/admin/api/v1/audit-log` | `audit.list` |

This route is a dedicated handler (not the declarative list adapter). It
accepts the paging parameters `page` and `page_size`, the range bounds `from`
and `to` (UTC epoch seconds, at most 366 days apart), and the exact-match
filters `user`, `action`, `result`, `target_type`, `target_id`. `offset` and
`limit` are arguments of the `audit.list` command, not query parameters; the
route computes them from the page. Results are newest-first; any `sort_by` /
`sort_direction` is `400 invalid_request`. Reading the log is itself audited
(an `audit.read` row, at most one per session per read-budget window).

### Exports

| Method | Route | Command | Perm |
|---|---|---|---|
| `POST` | `/admin/api/v1/exports/analytics` | `export.analytics` | `read` |
| `POST` | `/admin/api/v1/exports/url-pairs` | `link.export` | `read` |
| `POST` | `/admin/api/v1/exports/redirect-events` | `export.events` | `write` (Admin-only; the command raises its base `read` unconditionally) |
| `GET` | `/admin/api/v1/exports/{id}` | `job.get`, after re-checking ownership and the permission the job needed | the job's permission |

An export request returns `202 {"id","state"}`; the id has the form
`j-<digits>`. Export submits count against the mutation budget, and a `path`
member in the body is refused (`400 invalid_request`). The job record is
retrieved with `GET /admin/api/v1/exports/{id}` (read budget) and polled until
`state` is terminal; a finished job carries the content inline in
`result.data` (at most 1 MiB), with `result.rows` beside it. No file is written
on the server. A result over a cap fails the job with `invalid_field` and
carries no partial content. Only the user who started a job, holding the
required permission at read time, can read it; every other id (unknown,
evicted, someone else's, or insufficient role) returns the same `404
not_found`. `503 busy` means the completion audit row could not be written
yet; retry. Jobs live in memory only: they are lost on a server restart, and
only the most recent 256 are kept.

### Settings

| Method | Route | Command | Perm |
|---|---|---|---|
| `GET` | `/admin/api/v1/settings` | `system.info` | `read` |

Returns the shared `system.info` result, which includes a non-secret `privacy`
sub-object added by Milestone 0002: `identity_retention_days`,
`audit_retention_days`, `coarse_ip_granularity`, `fingerprint_provider`,
`tracking_enabled`, `masking`. Because the object is part of the shared
command, every `system.info` caller sees it, not only this route. Secrets
(salt, API keys, DSNs, TLS paths) are never included.

## Public tracking ingest endpoints

These two routes are on the **public** listener (not the admin listener) and
are present only when `--fingerprint-tracking-enabled` is `true` and
`--admin-enabled` is `true` with a usable salt. See
[fingerprinting.md](fingerprinting.md).

| Method | Route | Behaviour |
|---|---|---|
| `POST` | `/api/v1/tracking/fingerprint` | Accepts a fingerprint payload. Validates, rate-limits by TCP peer, enqueues. Returns `204` for accepted, consent drop (GPC/DNT), and queue overflow alike. |
| `POST` | `/api/v1/tracking/redirect-beacon` | Accepts a redirect beacon. Same handling; returns `204`. |

Refusals: `415` without `Content-Type: application/json`, `413` over the body
cap, `400 invalid_request` for a bad slug grammar, an unknown `provider` or an
implausible `collected_at`, `429` over the per-peer budget.

Body size is capped at `--fingerprint-tracking-max-body-bytes` (default 16384).
The Content-Type and body-size checks run first; GPC (`Sec-GPC: 1`) and DNT
(`DNT: 1`) are then checked before body validation and before throttling, and
either header causes an immediate `204` with no data stored.

## Rate budgets summary

| Budget | Flag | Default | Scope |
|---|---|---|---|
| Login attempts | `--admin-login-rate-limit` / `--admin-login-rate-window-seconds` | 10 / 60 s | Per (peer, username) and per peer |
| Read routes (incl. audit log, export result) | `--admin-list-rate-limit` / `--admin-list-rate-window-seconds` | 120 / 60 s | Per session |
| Mutation routes (incl. export submits) | `--admin-mutation-rate-limit` / `--admin-mutation-rate-window-seconds` | 30 / 60 s | Per session |
| Identity routes | `--admin-identity-rate-limit` / `--admin-identity-rate-window-seconds` | 30 / 60 s | Per session |
| Tracking ingest | `--fingerprint-tracking-rate-limit` / `--fingerprint-tracking-window-seconds` | 60 / 60 s | Per TCP peer |
