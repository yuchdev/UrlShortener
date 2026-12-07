# 03 - Frontend Console Users UI

> Amended 2026-12-03 per the Task 07.0 threat model (T-186..T-203) and rulings.

**Parent task:** 07.0 Console Users and Audit Log
**State:** ✅ Complete
**Depends on:** 01
**Blocks:** 05

## Objective

Build `ConsoleUsersPage` and its create / reset-password / disable / enable /
role-change dialogs over the Task 01.0 admin transport and the subtask 01
`user.*` endpoints. React + TypeScript + Vite + TanStack Router/Query/Table +
Tailwind, under `web/admin/` (npm, Node 22), reusing the Task 01.0/02.0
primitives (`PaginatedTable`, `ConfirmDialog`, `PermissionGate`, `apiClient`,
`useAuth`, `describeApiError`, the `LinkDetailPage`/`urlPairsApi` mutation flow).

## Files to add

```text
web/admin/src/api/consoleUsersApi.ts
web/admin/src/model/consoleUser.ts
web/admin/src/pages/ConsoleUsersPage.tsx
web/admin/src/components/admin/CreateConsoleUserDialog.tsx
web/admin/src/components/admin/ResetPasswordDialog.tsx
web/admin/src/components/admin/DisableUserDialog.tsx
web/admin/src/components/admin/RoleBadge.tsx
```

## API binding

`consoleUsersApi.ts` calls the admin-listener endpoints (subtask 01, one command
per route):

```text
GET    /admin/api/v1/console-users                              -> user.list
POST   /admin/api/v1/console-users                              -> user.create    {username,password,role}
PATCH  /admin/api/v1/console-users/{username}                   -> user.set_role  {role}
POST   /admin/api/v1/console-users/{username}/reset-password    -> user.reset_password {password}
POST   /admin/api/v1/console-users/{username}/disable           -> user.disable
POST   /admin/api/v1/console-users/{username}/enable            -> user.enable
```

`role` is one of `admin` | `read-only`. All mutating calls go through
`apiClient`, which attaches `X-CSRF-Token` from `useAuth`. `consoleUser.ts` Zod
schema: `{ username, role, status, created_at, last_login_at? }` - there is no
password-hash and no opaque-id field, and the UI never requests one.

## Requirements

1. `ConsoleUsersPage` at `/admin/console-users`, wrapped in `PermissionGate` on
   `manage_users` (from the `auth.me` `permissions[]` hint); the nav item is
   hidden for read-only users. The server is the authority - `PermissionGate` is
   a UX hint only.
2. `PaginatedTable` with columns `Username, Role, Created At, Last Login, Status,
   Actions`; server-side paging/sort (contract C3); no auto-refresh.
3. `CreateConsoleUserDialog`, `ResetPasswordDialog`, `DisableUserDialog` use
   React Hook Form + Zod, require CSRF via `apiClient`, and invalidate the
   `['consoleUsers', ...]` query on success. An enable action reuses the
   disable-dialog pattern.
4. `RoleBadge` matches the `RiskBadge`/`StatusBadge` conventions (Task 03.0).
5. Role change goes through `PATCH /console-users/{username}` (`user.set_role`),
   via a small dialog, reflected after success (no optimistic state).

### Password handling (T-188/T-200, ruling 10)

- Password fields use `autocomplete="new-password"` and are **never** placed in
  the TanStack Query cache, a URL/search param, a log, or any error text.
- The password lives in React state only for the request's lifetime and is
  cleared from component state as soon as the request settles (success or error).
- Client validation mirrors the backend 12..1024-byte rule; the field value is
  never echoed back in a validation message.
- No "generated password" reveal/copy flow exists (there is no server-generated
  password path in this milestone).

### Confirmation, self-action, and mid-session eviction (T-195/T-200, ruling 10)

- Confirmation dialogs name the **target user** for disable, role change, and
  password reset; a self-action (target == the logged-in user) is flagged in the
  dialog ("this will sign you out").
- Self-action guards are mirrored client-side (the UI warns and still lets the
  server be the authority), but there is no optimistic state and no client-side
  last-admin computation - the server enforces the last-admin rule and the UI
  surfaces its `invalid_request` message via `describeApiError`.
- Double-submit is guarded (the submit button is disabled while the mutation is
  in flight).
- A mutation `429 rate_limited` is surfaced (with `Retry-After` when present) and
  not masked by any auto-refresh.
- A user disabled or demoted mid-session is bounced correctly: a `401` purges the
  session cache and redirects to login (reuse the Task 01.0 `clearSession`
  pattern); a `403 not_authorized` moves to a not-permitted state and purges the
  console caches.

## Constraints

- Never render or accept a password value outside `CreateConsoleUserDialog`'s and
  `ResetPasswordDialog`'s own flows.
- The frontend is decoupled from CMake/CTest; verify with `npm run lint`,
  `npm run typecheck`, `npm run test`, `npm run build`.

## Success criteria

- [ ] Admin can create, disable, re-enable, and reset the password of a console
      user via dialogs (confirmation names the target; self-action flagged).
- [ ] Admin can change a user's role and see it reflected in the table (no
      optimistic state; double-submit guarded).
- [ ] A password never enters the query cache, a URL, a log, or error text; the
      field is cleared when the request settles and uses `autocomplete="new-password"`.
- [ ] Read-only user does not see the Console Users nav item or page.
- [ ] A mid-session disable/demote bounces the actor (`401` -> login with cache
      purge; `403` -> not-permitted state); a mutation `429` is surfaced.
- [ ] `npm run lint|typecheck|test|build` pass for the added files.
