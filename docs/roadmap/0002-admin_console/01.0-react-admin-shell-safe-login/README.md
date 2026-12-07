# Task 01.0 - React Admin Shell and Safe Login Integration

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ⬜ Not started

## Scope

Create the React admin application shell and connect it to the **dedicated
loopback admin listener** so that `/admin` becomes usable end to end (login,
protected navigation, logout) before any analytics exist. This task also lays
the audit **write** foundation and the first-admin bootstrap CLI that every
later task relies on. It does not implement analytics data - `DashboardPage`
and `SettingsPage` are shells populated by later tasks (03.0, 08.0).

Per [ADR 0004 §1-2, §4, §8](/docs/adr/0004-admin-console-reconciliation.md), the
shell establishes every cross-cutting piece every later page depends on:

- the React app scaffold (Vite / TanStack Router / TanStack Query providers);
- a **separate** `AdminHttpServer` bound to loopback (`127.0.0.1` by default),
  distinct from the public `0.0.0.0` application listener, dispatching to an
  admin `Router` built by `admin::AdminRouterBuilder`;
- the transport auth/session/CSRF layer (`admin_session_middleware`,
  `admin_csrf`, `admin_auth_endpoints`) over the existing `AuthBrokerService`;
- the SPA static-asset handler (`admin_static_assets`);
- the `auth.me` registry command (no secret side-channel);
- the audit **write** path (`admin_audit_log` migration, `IAdminAuditRepository`,
  `admin::PersistentAuditSink` installed on the admin runtime);
- the `admin-create-first-admin` one-shot CLI over `FirstAdminBootstrap`;
- the `AuthProvider` / `ProtectedRoute` / `PermissionGate` trio and the layout
  chrome (`Sidebar`, `TopBar`).

See [plan.md - Shared contract C2](/docs/roadmap/0002-admin_console/plan.md) for
the auth/session model this task must implement exactly, and
[plan.md - Shared contract C7](/docs/roadmap/0002-admin_console/plan.md) for the
single audit trail.

## Subtasks

Rows are listed in **execution order**, not file-number order.

| # | Document | Status | Blocks |
|---|----------|--------|--------|
| 01 | [Frontend app shell](01-frontend-app-shell.md) | ✅ Complete | 03 |
| 02 | [Backend session auth](02-backend-session-auth.md) | ✅ Complete (admin TLS session not built: non-loopback bind refused) | 05, 03 |
| 05 | [Audit-write foundation and first-admin CLI](05-audit-write-foundation-and-first-admin-cli.md) | ✅ Complete | 03, 04 |
| 03 | [Frontend auth integration](03-frontend-auth-integration.md) | ✅ Complete (mocked HTTP; reconciled with the real backend in 04) | 04 |
| 04 | [Tests and e2e](04-tests-and-e2e.md) | ✅ Complete | none |

Execution order is 01 -> 02 -> 05 -> 03 -> 04: subtask 02 stands up the admin
listener and auth endpoints, but a successful login and any e2e flow are
impossible until subtask 05 creates the first admin (and installs the audit
sink the login/denial events and every later mutating command write to), so 05
runs before the frontend auth integration (03) and the tests (04). File numbers
are left unchanged (05 is appended, nothing renumbered) to keep relative links
stable.

## Key constraints

- The admin console is reachable **only** over the loopback admin listener
  (`--admin-port`, binds `127.0.0.1` by default); the public `0.0.0.0` listener
  never serves `/admin`, login, or any `manage_users` command (ADR 0004 §1, §3).
- CLI / TUI / stdio modes bind **no** socket, including no admin listener
  (contract C5 of Milestone 0006); the admin acceptor is constructed only in
  server mode and only when `--admin-enabled`.
- No browser-side credential storage; auth state is derived only from the
  server session via `GET /admin/api/v1/auth/me` - never from `localStorage`.
- The admin backend adds **no** credential logic of its own: it reuses
  `AuthBrokerService` (`verifyPassword`/`createSession`/`introspectToken`/
  `revokeToken`) unchanged, hash-only persistence preserved (ADR 0004 §2).
- CSRF is a synchronizer token `hex(HMAC-SHA256(key, session.id))` delivered in
  the `auth.me` response body and required as `X-CSRF-Token` on every mutating
  request (ADR 0004 §2).
- `PermissionGate` hides admin-only UI but is never the security boundary; the
  backend authorizes solely on the session-derived `ControlSet` inside
  `CommandRegistry::execute` (ADR 0004 §2, §5; plan.md C2/C6).
- Login success, login failure, logout, and permission-denied are rows in the
  single `admin_audit_log` trail written by the transport, and every mutating
  command is audited by `PersistentAuditSink` (ADR 0004 §8; plan.md C7). No
  secret (raw token, password) and no argument value ever enters an audit row.
- This task gates every other task in the milestone: nothing else is reachable
  until login, the protected-route shell, the audit sink, and the first admin
  all work.
