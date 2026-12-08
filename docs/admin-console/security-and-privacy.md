# Security and Privacy

This document describes the security model of the admin console: the loopback
listener, session and CSRF, roles, the unified audit trail, the masking matrix,
and export policy. An operator reading only this file should have enough context
to run the console securely without consulting the roadmap or ADR.

For the full design rationale see
[ADR 0004 §2-11](../adr/0004-admin-console-reconciliation.md).

## Loopback admin listener

The admin console is served by a dedicated acceptor (`AdminHttpServer`) on a
separate TCP port, bound to `127.0.0.1` by default. Any non-loopback
`--admin-bind-address` value is **refused at startup** (admin TLS is not
implemented; a non-loopback plain-HTTP bind would expose session cookies on the
network).

The public `0.0.0.0` shortener listener serves no `/admin` route and exposes no
admin command. The admin commands (`auth.me`, `analytics.*`, `visitor.*`,
`fingerprint.*`, `ip.*`, `user.*`, `audit.list`, `export.*`) exist only in the
admin listener's own command registry, so the public command API
(`POST /api/v1/commands`), `cmd`, `serve-stdio` and the TUI never contain
them, regardless of the caller's role.

Every admin request must carry a `Host` header naming `127.0.0.1`,
`localhost` or `[::1]` with the admin port (or the configured bind address).

**Operational requirement:** never expose the admin port to the network. Access
it over an SSH tunnel or on the same host only.

## Session model

| Attribute | Value |
|---|---|
| Cookie name | `admin_session` |
| Cookie value | A `AuthBrokerService`-issued 64-hex session token. Stored only as its SHA-256 hash server-side. |
| Cookie flags | `HttpOnly`; `SameSite=Strict`; `Path=/admin`; `Max-Age` = `--admin-session-absolute-seconds`. `Secure` is set only if the connection is TLS (not set on plain-HTTP loopback, where it would prevent the browser from sending the cookie). |
| Idle expiry | `--admin-session-idle-seconds` (default 1800 s). The session `lastUsedAt` is bumped on every authorized request. |
| Absolute expiry | `--admin-session-absolute-seconds` (default 28800 s = 8 h). |
| Storage | Sessions are rows in `admin_auth.db`; they outlive a server restart until they expire or are revoked. |
| Login errors | Generic: a wrong password, an unknown username, an inactive user and a missing field all return `401 not_authenticated` with no field detail. |
| Login throttle | `--admin-login-rate-limit` (default 10) attempts per `--admin-login-rate-window-seconds` (default 60 s), counted per (peer, username) and, independently, per peer; successful logins count too. Over-limit: `429 rate_limited` with no credential check. If the throttle cannot record the attempt (storage contention), the login is refused with `503 busy`, again with no credential check. |
| Password hashing | PBKDF2-SHA256, 100 000 iterations. |

## CSRF

Every mutating method (`POST`, `PATCH`, `PUT`, `DELETE`) under
`/admin/api/v1/*` except `POST .../auth/login` requires an `X-CSRF-Token`
header. The token is `hex(HMAC-SHA256(URL_SHORTENER_ADMIN_CSRF_KEY, session_id))`
and is delivered to the browser in the body of the login response and of
`GET /admin/api/v1/auth/me` (synchronizer-token pattern; the session cookie is
`HttpOnly` and inaccessible to JS). A missing or wrong token returns
`403 csrf_failed`. Mutating requests, login included, must also carry
`Content-Type: application/json` (`415 unsupported_media_type` otherwise), and
an `Origin` (or, without it, `Referer`) header that is present must name an
allowed admin host.

`URL_SHORTENER_ADMIN_CSRF_KEY` is a secret, never logged, and must be at least
32 bytes (a shorter value is refused at startup). If unset, a random key is
generated at startup; after a restart the tokens issued earlier no longer
verify, and the console obtains a new one from `auth/me`.

## Roles and permissions

Two roles map onto the existing `ControlSet` values:

| Wire role | `ControlSet` | Registry `Permission` held |
|---|---|---|
| `admin` | `Admin` | `read`, `write`, `migrate`, `manage_users` |
| `read-only` | `User` | `read` |

The `permissions[]` array returned by `auth.me` is a UI hint computed from the
role for `PermissionGate`. The backend authorizes solely on the registry
`Permission` via `AccessGuard`.

UI-permission to registry-Permission mapping:

| UI permission(s) | Registry `Permission` | Who holds it |
|---|---|---|
| `analytics:read`, `url_pairs:read`, `settings:read`, `exports:create_aggregate` | `read` | Admin, read-only |
| `url_pairs:write`, `visitor_profiles:read`, `fingerprints:read`, `ips:read`, `exports:create_raw` | `write` | Admin only |
| `console_users:manage`, `audit_log:read` | `manage_users` | Admin only |

The identity explorer (visitor/fingerprint/IP list, detail, related) and the
per-link visitor list (`analytics.link_visitors`) require `write`
(Admin-only). A read-only session receives `403 not_authorized`. Listing links
with `status=all` or `status=deleted` (`link.list`, `analytics.links`) and the
raw redirect-event export (`export.events`) are raised to `write` as well.

`user.*` commands are registered only in the admin runtime (not reachable from
the public API, `cmd`, `serve-stdio`, or the TUI). `manage_users` commands are
permitted over the admin transport only.
See [ADR 0004 §3](../adr/0004-admin-console-reconciliation.md#3-narrow-amendment-to-adr-0002-manage_users-over-the-admin-transport).

## Unified audit trail

A single `admin_audit_log` table is written by two sources:

1. **Command audits.** `PersistentAuditSink` (the admin runtime's
   `commands::IAuditSink` implementation) records every mutating command
   automatically: action name, sorted field names (never values), result.
2. **Transport events.** `AdminAuthService` writes `login.success`,
   `login.failure`, `login.throttled` and `logout`; `AdminSessionMiddleware`
   writes `permission_denied`; the command endpoints write `audit.read`, the
   identity read rows, and the export rows (request, `<command>.completed` /
   `<command>.failed`, `export.result.read`). Each carries the HMAC-hashed
   peer address when one is available; the export request and completion rows
   and the identity read rows also carry the `request_id`. The repetitive ones
   (`login.throttled`, `permission_denied`, `audit.read`, identity reads,
   `export.result.read`) are bounded to one row per key per window.
3. **Retention jobs.** Each run that deletes rows records an
   `admin.audit_retention` or `admin.identity_retention` summary row.

`audit.list` reads **only** `admin_audit_log` (not the broker's internal
`auth_audit_log`). It is Admin-only (`manage_users` permission).

### What the audit trail guarantees

- **Completion row written before result is returned.** For export jobs, the
  `<command>.completed` or `<command>.failed` row is written (and its write
  confirmed) before the result is returned to the browser. If the write fails,
  the endpoint answers `503 busy` with no body until it succeeds. The row is
  written once, when the owner first reads the finished job, not when the job
  ends: a job never read back has only its request row, and its result never
  left the server.
- **Request and retrieval rows are best-effort.** The initial export submit row
  and the `export.result.read` retrieval row may be lost under database error.
  So are the login, logout, denial and read-audit rows.
- **Field names, never values.** Audit rows record the sorted names of
  arguments supplied (e.g. `{"fields":["enabled"]}`), never argument values,
  result bodies, or secrets.
- **Source IP as hash.** `source_ip_hash` is an HMAC of the peer address;
  `audit.list` returns a `source_present` boolean, never the hash.

### Retention

Both `admin_audit_log` and `auth_audit_log` are retained for
`--admin-audit-retention-days` (default 365, floor 30). A value below 30 or
non-positive is refused at startup. Deletion is time-only and runs hourly in
bounded batches of 500 rows.

### `audit.list` filters

`from`, `to` (UTC epoch seconds), `user`, `action`, `result`, `target_type`,
`target_id`. The five text filters are exact-match; no substring search.
Newest-first; `sort_by` is refused.

## Masking matrix

Masking is applied by `admin::MaskingService` through a single code path shared
by the live API and all exports. The matrix is the same for every role (there
is no full-IP or raw-fingerprint surface for any role):

| Field | Every role (Admin and read-only) |
|---|---|
| IP address | Coarse display only: IPv4 `/24`, IPv6 `/48` (`ip_coarse`). No full IP, no `ip_hash` in any response. |
| Raw fingerprint components | Never stored, never returned. |
| Fingerprint / visitor identifiers | Opaque per-table 32-hex surrogate ids only. The stored HMAC join keys (`fingerprint_hash`, `visitor_id_hash`, `ip_hash`) stay server-side and never appear in any response, error, log, audit row, or URL. |
| `client_id_hash` | Never returned by any admin console route. |
| Masked-out fields | Absent from JSON (not `null`). |

IP hashes are computed over the coarsened value, so a salt leak reveals at most
the `/24`/`/48`. The three identity hash types use domain-separated HMAC subkeys
derived from `URL_SHORTENER_ANALYTICS_HASH_SALT` (no additional secret needed).

**Known limitation (accepted):** counts are exact with no minimum-cohort floor.
A small cohort may allow an operator to single out an individual.

## Export policy

Exports apply the **same** `MaskingService` as the live API.

| Export kind | Permission | Notes |
|---|---|---|
| Analytics export (`export.analytics`) | `read` (both roles) | Aggregates only; no per-event rows. |
| URL-pair export (`link.export`) | `read` (both roles) | Link metadata only. |
| Raw redirect-event export (`export.events`) | `write` (Admin-only, unconditionally) | Masked event rows; no `client_id_hash`. With or without a slug; at most 50 000 rows. |

Result delivery is always inline (no server-written files; a `path` argument
is refused). Results are bounded to 1 MiB, the range to 366 days, the
analytics export to 10 000 rows; jobs that exceed a cap fail with
`invalid_field` and return no partial content. Only the user who submitted the
job, holding the required permission at read time, can retrieve the result.
Every unreadable id (unknown, evicted, another user's, or a role that no
longer suffices) answers the same `404 not_found`, and the refusal is still
audited.

Export jobs and their results are held in memory only: they are **lost on a
server restart**, and only the most recent 256 jobs are kept.

Audit rows: request (on submit, best-effort), completion/failure (written
before the result is returned), and retrieval (best-effort, one per session
per window).

## Fingerprinting scope

Fingerprint tracking is off by default. The public tracker bundle
(`web/tracker/`) is built and tested but **not deployed**: the server serves
no tracker asset. The Fingerprint Pro integration is **fixture-only**: the
only client implementation is a test fixture, the server makes no outbound
call, and every identity is treated as client-reported and unverified. See
[fingerprinting.md](fingerprinting.md).

## Security hardening notes

- On the public listener (tracking routes included) the body limit is enforced
  while reading: a declared over-limit body returns `413` without being
  buffered. The admin listener checks the request target and body against
  `--max-request-target-length` / `--max-request-body-bytes` before dispatch
  (`414 target_too_large`, `413 payload_too_large`); admin mutation and export
  routes additionally cap the body at 16 KiB (`400 invalid_request`).
- Security headers are set on every admin response:
  `X-Content-Type-Options: nosniff`, `Referrer-Policy: no-referrer`,
  `X-Frame-Options: DENY`, plus `Cache-Control: no-store` on API responses and
  a restrictive `Content-Security-Policy` on the SPA's HTML.
- Host allowlist and Origin check guard against DNS rebinding; a refused
  `Host`/`Origin` on an API route returns `401 not_authenticated` (same as an
  expired session), and a refused `Host` on a static route returns `404`.
- An unhandled storage error on the admin listener (for example a locked
  database) is answered with a fixed `503 busy`; it does not terminate the
  process, and the admin I/O thread resumes with a bounded backoff.
- Passwords for `user.create`/`user.reset_password` are marked `secret` in the
  `ArgSpec`; they are never logged, traced, echoed in errors, or stored; the
  plaintext is zeroed after hashing.
- The last active Admin cannot be disabled or demoted (enforced in one
  transaction).
- `disable`, `reset_password`, and a real role change revoke the target's
  sessions.

### Known residual risks

- Step-up re-authentication for user management is not implemented.
- Under database-lock contention a login attempt whose throttle bookkeeping
  cannot be recorded is refused with `503 busy` before any credential check
  and writes no audit row (no session is issued).
- Audit rows other than the export completion/failure row are best-effort.
- Counts are exact, with no minimum-cohort floor (see the masking matrix).
- `Expect: 100-continue` is not answered.
- Postgres was not exercised for the identity contract tests or migration 008.

The Task 06.0 close review also recorded three residuals that the current
source addresses: a failed login under lock contention could go uncounted (now
refused as above), the `503 busy` response lacked the security headers (it now
carries them), and the admin I/O resume loop had no backoff (it now has a
bounded one).
