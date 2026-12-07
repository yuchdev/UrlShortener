# 04 - Tests and E2E

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent task:** 01.0 React Admin Shell and Safe Login Integration
**State:** ✅ Complete
**Depends on:** 03, 05
**Blocks:** none

## Objective

Cover the admin listener, transport auth, audit-write foundation, and the
frontend auth integration with backend unit/integration/contract tests, frontend
unit tests, and an end-to-end login flow, plus the MSW mock-server
infrastructure every later frontend test subtask reuses. All backend admin tests
follow the `register_labeled_cpp_tests` convention with the `admin__<stem>`
target prefix ([ADR 0004 §13](/docs/adr/0004-admin-console-reconciliation.md)).

## Files to add

Frontend:

```text
web/admin/src/pages/LoginPage.test.tsx
web/admin/src/auth/ProtectedRoute.test.tsx
web/admin/src/auth/PermissionGate.test.tsx
web/admin/src/test/msw/handlers.ts
web/admin/src/test/msw/server.ts
```

Backend (snake_case, numeric prefix; listed in `ADMIN_UNIT_SOURCES` /
`ADMIN_INTEGRATION_SOURCES` in `sources.cmake`; target = `admin__<stem>`):

```text
tests/unit/admin/01_admin_csrf_test.cpp
tests/unit/admin/02_admin_session_middleware_test.cpp
tests/unit/admin/03_admin_static_assets_test.cpp
tests/unit/admin/06_admin_no_listener_in_local_modes_test.cpp
tests/integration/admin/01_admin_auth_api_test.cpp
```

(The `admin__01_admin_audit_repository_contract`, `admin__04_persistent_audit_sink_test`,
and `admin__05_first_admin_cli_test` targets are authored in subtask 05; this
subtask assumes them green.)

E2E:

```text
web/admin/e2e/login.spec.ts
```

## Requirements

1. `web/admin/src/test/msw/handlers.ts` + `server.ts` stand up a mocked
   `/admin/api/v1/auth/*` surface reusable by every later frontend test subtask -
   a base handler list plus per-test overrides, additive (later subtasks extend
   `handlers.ts`, never replace it). The `auth/me` mock returns
   `{username, role, permissions[], csrf_token}`.
2. `LoginPage.test.tsx`: empty-field validation, generic wrong-credential error
   rendering, successful-login redirect to `/admin/dashboard`.
3. `ProtectedRoute.test.tsx`: all three auth states (`checking`, `anonymous`,
   `authenticated`).
4. `PermissionGate.test.tsx`: hidden-vs-visible rendering for a role-derived
   permission the mocked user does and does not have; assert a read-only user
   does not see `Console Users`.
5. `admin__02_admin_session_middleware_test` exercises the middleware directly
   (no network): authenticated accept; anonymous -> `not_authenticated`;
   **idle-expired** session -> `not_authenticated` (advance a `ManualClock` past
   `admin.session_idle_seconds`); mutating request with a missing/invalid
   `X-CSRF-Token` -> `csrf_failed`; `POST /auth/login` exempt from both checks.
6. `admin__01_admin_csrf_test` covers derive/verify, constant-time comparison,
   and wrong-key rejection.
7. `admin__06_admin_no_listener_in_local_modes_test` asserts that `cmd`/`tui`/
   `serve-stdio` construct **no** admin acceptor and bind no socket (contract
   C5), mirroring `commands__79_no_http_server_in_local_modes_test`.
8. `admin__01_admin_auth_api_test` is an integration test against the running
   admin router: login success, login failure, authenticated `auth.me`,
   anonymous `auth.me`, logout; assert the listener binds **loopback only**
   (`127.0.0.1`), that `POST /auth/logout` requires a valid `X-CSRF-Token`
   (missing -> `csrf_failed`), and that error bodies use the common
   `{error:{code,message,request_id}}` shape with the correct transport codes.
9. `login.spec.ts` is a Playwright e2e test: an unauthenticated visit to
   `/admin/dashboard` redirects to `/admin/login`; a valid login (against an
   admin created via `admin-create-first-admin`, subtask 05) lands on
   `/admin/dashboard` and shows the shell.

## Constraints

- Drop every "reuse the safe-login verifier"/"safe-login surface" assumption
  from the superseded spec: there is no separate safe-login HTTP surface; auth
  is the admin listener over `AuthBrokerService` (ADR 0004 §2).
- Unit tests must not depend on network access; only the e2e spec and the
  integration test drive a real (or fully mocked) backend.
- Keep MSW handlers additive - later subtasks (02.0/04, 03.0/03, ...) extend
  `handlers.ts` rather than replacing it.

## Verification commands

Frontend, from `web/admin/`:

```bash
npm run lint
npm run typecheck
npm run test
npm run build
# e2e (headless):
npx playwright test e2e/login.spec.ts
```

Backend, from the repo root (build only, never reconfigure the build dir):

```bash
cmake --build cmake-build --target admin__01_admin_csrf_test admin__02_admin_session_middleware_test admin__03_admin_static_assets_test admin__06_admin_no_listener_in_local_modes_test admin__01_admin_auth_api_test
ctest --test-dir cmake-build -R "^admin__" --output-on-failure
```

## Success criteria

- [ ] All frontend unit tests pass under `npm run test`; `login.spec.ts` passes
      headless.
- [ ] All `admin__*` backend unit/integration tests pass under CTest.
- [ ] Anonymous user cannot access `/admin/dashboard` (asserted by both a
      frontend unit test and the e2e spec) and cannot call `/admin/api/v1/*`
      except `POST /auth/login` (`not_authenticated`).
- [ ] A mutating request without a valid CSRF token is rejected (`csrf_failed`),
      and an idle-expired session is treated as unauthenticated.
- [ ] The admin listener binds loopback only; local modes bind no admin socket.
- [ ] Read-only user can log in and see the dashboard shell but not the
      `Console Users` nav item.
