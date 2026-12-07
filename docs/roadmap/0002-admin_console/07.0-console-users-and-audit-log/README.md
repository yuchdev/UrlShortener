# Task 07.0 - Console Users and Audit Log

> Amended 2026-12-03 per the Task 07.0 threat model (T-186..T-203) and rulings.

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ⬜ Not started

## Scope

Expose console-user management (the people who log into the admin console - not
external visitor profiles) as `user.*` registry commands (permission
`manage_users`) over the existing `UserManagementService`, and deliver the
**read** side of the single admin audit trail (`audit.list` over
`IAdminAuditRepository`/`admin_audit_log`), plus **time-only retention** for both
`admin_audit_log` and the broker's `auth_audit_log`. The audit **write** path
(`admin::PersistentAuditSink` + the `admin_audit_log` migration) is owned by Task
01.0 (ADR 0004 §8); this task does not build a bespoke `AuditLogger`. See
[ADR 0004 §3, §5-8](/docs/adr/0004-admin-console-reconciliation.md).

This task is also the **first** point at which a read-only console user can be
created, so it owns the real-browser/real-server e2e proving the read-only
restrictions that Tasks 01.0-04.0 could only mock (subtask 05, ruling 11).

## Subtasks

| # | Document | Status | Blocks |
|---|----------|--------|--------|
| 01 | [Backend console users](01-backend-console-users.md) | ✅ Complete | 03 |
| 02 | [Backend audit log (read side + retention)](02-backend-audit-log.md) | ✅ Complete (dedicated audit-log route handler; see status notes) | 04 |
| 03 | [Frontend console users UI](03-frontend-console-users-ui.md) | ✅ Complete (mocked HTTP; reconciled with the real routes in 05) | 05 |
| 04 | [Frontend audit log UI](04-frontend-audit-log-ui.md) | ✅ Complete (mocked HTTP; reconciled with the real routes in 05) | 05 |
| 05 | [Tests](05-tests.md) | ✅ Complete | none |

## Execution order

`01 -> 02 -> 03 -> 04 -> 05`. 01 and 02 are backend and independent of each
other except that both reuse the Task 01.0 audit write path and the Task 02.0
route adapter; build 01 first because it defines the shared `{username}`
path-token kind and the secret-argument mechanism that 02's tests reference.

**What the frontend can be built against while the backend is in progress.**
Subtasks 03 and 04 depend only on the HTTP contract (routes, request/response
shapes, error envelope) defined here and the Task 01.0/02.0 primitives
(`PaginatedTable`, `ConfirmDialog`, `UntrustedText`, `PermissionGate`,
`apiClient`, `useAuth`, `describeApiError`). They are built against MSW handlers
that mirror the route table and result-key sets in subtasks 01/02 (synthetic
passwords only - never a realistic secret in a committed fixture), so frontend
work can proceed in parallel with the backend and is reconciled against the real
server only in the subtask 05 e2e.

## Depends on

- **Task 01.0** - admin loopback listener, session/CSRF middleware,
  `AuthBrokerService` wiring, the credential/session store, `auth.me`, the
  first-admin CLI, and the audit WRITE foundation (`admin_audit_log` migration +
  `admin::PersistentAuditSink`, including `recordTransportEventBounded`).
- **Task 02.0** - the route->command adapter, pagination contract (C3), the
  shared error envelope (C4), the per-session read and mutation rate limiters,
  and (from Task 04.0) the single-`{slug}` path-template + mutation route kinds
  that this task generalizes to a `{username}` token kind.

## Key constraints

- `user.*` and `audit.list` are registry commands built into the one admin
  `CommandRegistry` (contract C11); the REST surface is the thin
  `/admin/api/v1/console-users` and `/admin/api/v1/audit-log` route->command
  adapter (ADR 0004 §7). No `src/admin/controllers/*`, no `ConsoleUsersRepository`,
  no `ConsoleUserDto`, no `AuditLogger`.
- `user.*` is registered **only** in the admin runtime (`CommandRuntimeOptions::admin`
  present). It is refused over the public command API (ADR 0004 §3 amends ADR
  0002) and resolves to `command.not_found` on the local `cmd`/`serve-stdio`/`tui`
  runtimes. Over the admin transport it requires an Admin session via
  `Permission::manage_users`; the first-admin CLI stays the only local user path
  (plan contracts C6/C7).
- `audit.list` requires an **Admin** session (`Permission::manage_users`); a
  read-only (`ControlSet::User`) session cannot read the trail.
- One queryable trail (`admin_audit_log`) read by `audit.list`; every sensitive
  action (user mutation, URL-pair disable, export, login, permission-denied) is
  audited with no argument values or secrets (plan contract C7); `source_ip_hash`
  is HMAC-only and is **never** returned in full by `audit.list`.
- Passwords for `user.create`/`user.reset_password` are operator-supplied
  command arguments marked **secret** in the ArgSpec; the command layer never
  logs, traces, echoes, audits (names only), stores, or returns their value, and
  zeroises the plaintext after hashing (subtask 01).
- The last active Admin cannot be disabled or demoted; password reset revokes the
  target's sessions (subtask 01).
- Step-up re-authentication for destructive user operations is **out of this
  milestone** (T-202): a stolen Admin session can create/disable/reset within the
  mutation rate budget. Recorded as the highest-leverage future hardening; the
  session + CSRF + mutation-rate-limit is the accepted near-term control.
- CLAUDE.md stands: auth broker local-only, no `0.0.0.0` admin surface.
