# 03 - Frontend Auth Integration

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent task:** 01.0 React Admin Shell and Safe Login Integration
**State:** ✅ Complete
**Depends on:** 01, 02, 05
**Blocks:** 04

## Objective

Wire the React shell (subtask 01) to the admin-listener auth endpoints (subtask
02, backed by the audit sink / first admin from subtask 05): the
`AuthProvider`/`ProtectedRoute`/`PermissionGate` trio, the API client, the login
page, and role-aware navigation/top-bar rendering. All auth state derives
**only** from `GET /admin/api/v1/auth/me`
([ADR 0004 §2, §4](/docs/adr/0004-admin-console-reconciliation.md)).

## Files to add

```text
web/admin/src/auth/AuthProvider.tsx
web/admin/src/auth/ProtectedRoute.tsx
web/admin/src/auth/PermissionGate.tsx
web/admin/src/auth/authTypes.ts
web/admin/src/auth/useAuth.ts
web/admin/src/api/apiClient.ts
web/admin/src/api/authApi.ts
web/admin/src/model/auth.ts
web/admin/src/pages/LoginPage.tsx
```

## Requirements

1. `AuthProvider` loads `GET /admin/api/v1/auth/me` on startup and exposes auth
   state `checking | authenticated | anonymous | error`. The response is
   `{username, role, permissions[], csrf_token}`; `permissions[]` is a
   role-derived **UI hint** only (ADR 0004 §5), and `csrf_token` is held in
   memory for `apiClient` to attach.
2. `ProtectedRoute`: `checking` -> app loader; `anonymous` -> redirect to
   `/admin/login`; `authenticated` -> render the route.
3. `PermissionGate` hides controls the current user's `permissions[]` does not
   include; it is **never** a security boundary (plan.md C2). Use it to hide the
   `Console Users` nav item for read-only users.
4. `apiClient.ts` targets same-origin `/admin/api/v1/*` (the admin listener;
   never the public `0.0.0.0` host), sends every request with
   `credentials: 'include'`, and attaches `X-CSRF-Token` (from the auth state's
   `csrf_token`, which came from `auth.me`) on mutating requests
   (`POST`/`PATCH`/`PUT`/`DELETE`). It parses `{error:{code,message,request_id}}`
   responses into typed frontend errors; the error vocabulary is the as-built
   command codes plus the transport-only `not_authenticated` / `csrf_failed`
   (ADR 0004 §7; plan.md C4). On a `401 not_authenticated` it transitions auth
   state to `anonymous`.
5. Auth state lives only in memory / the React Query cache backed by the server
   session - never `localStorage`, never a token in JS-readable storage (the
   session cookie is `HttpOnly`).
6. `LoginPage` posts to `POST /admin/api/v1/auth/login` with `{username,
   password}`, shows field-level and request-level validation errors (a bad
   credential renders the generic `401` message), and redirects to
   `/admin/dashboard` (never `/admin/url-pairs`) on success.
7. Wire `TopBar` (from subtask 01) to show the real username, role badge, and a
   logout button that calls `POST /admin/api/v1/auth/logout` (with the CSRF
   header) and clears the query cache.

## Constraints

- `auth/me` query key is `['auth', 'me']` with a 60s stale time.
- Do not hand-roll fetch calls outside `apiClient.ts`/`authApi.ts` - every later
  API module builds on this client, and the CSRF/credentials wiring lives in one
  place.
- Do not read or construct CSRF tokens anywhere but from the `auth.me` response
  (synchronizer-token pattern; the cookie is `HttpOnly` and unreadable by JS).

## Verification commands

Run from `web/admin/`:

```bash
npm run lint
npm run typecheck
npm run test
npm run build
```

## Success criteria

- [ ] Anonymous user hitting `/admin/dashboard` is redirected to `/admin/login`.
- [ ] Successful login redirects to `/admin/dashboard`.
- [ ] `LoginPage` renders the generic error for bad credentials.
- [ ] Read-only user does not see the `Console Users` nav item.
- [ ] Logout clears session and returns the user to `/admin/login`.
- [ ] The `csrf_token` from `auth.me` is attached as `X-CSRF-Token` on a
      mutating request (verified against a mocked API in subtask 04).
