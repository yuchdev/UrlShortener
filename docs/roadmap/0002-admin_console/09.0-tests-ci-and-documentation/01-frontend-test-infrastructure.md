# 01 - Frontend Test Infrastructure

> Amended 2026-12-02 per ADR 0004 (minor amend: MSW handlers target the admin
> listener's `/admin/api/v1/*` endpoints/commands; corrected to five package
> scripts).

**Parent task:** 09.0 Tests, CI, and Documentation
**State:** ✅ Complete
**Depends on:** none (consolidates infrastructure introduced piecemeal by tasks
01.0 and 03.0–08.0's test subtasks)
**Blocks:** none

## Objective

Finalize the shared Vitest/Playwright configuration and package scripts under
`web/admin/`, and add the e2e smoke suite covering login, dashboard, permissions,
and URL pairs end to end against the loopback admin listener.

## Files to add

```text
web/admin/vitest.config.ts
web/admin/playwright.config.ts
web/admin/src/test/setupTests.ts
web/admin/src/test/msw/handlers.ts
web/admin/src/test/msw/server.ts
web/admin/e2e/login.spec.ts
web/admin/e2e/dashboard.spec.ts
web/admin/e2e/permissions.spec.ts
web/admin/e2e/url-pairs.spec.ts
```

`web/admin/src/test/msw/handlers.ts`/`server.ts` and `e2e/login.spec.ts` already
exist from task 01.0's test subtask — this subtask consolidates them into the
final shared config and extends `handlers.ts` with every `/admin/api/v1/*`
endpoint added by tasks 02.0–08.0, rather than recreating them.

## Package scripts (five)

`web/admin/package.json` must include the five CI-driving scripts (plus the dev
conveniences `dev`, `preview`, `test:watch`):

```json
{
  "scripts": {
    "dev": "vite",
    "build": "tsc -b && vite build",
    "preview": "vite preview",
    "lint": "eslint .",
    "typecheck": "tsc -b --noEmit",
    "test": "vitest run",
    "test:watch": "vitest",
    "e2e": "playwright test"
  }
}
```

The five scripts CI runs and this task verifies are `build`, `lint`, `typecheck`,
`test`, `e2e`.

## Requirements

1. `vitest.config.ts` wires `setupTests.ts` (jsdom environment, testing-library
   matchers, MSW server lifecycle hooks).
2. `playwright.config.ts` targets the built/served admin app (or the Vite dev
   server) with a reasonable default browser project.
3. `dashboard.spec.ts`: login -> land on `/admin/dashboard` -> see populated (or
   correctly empty) metrics.
4. `permissions.spec.ts`: read-only login -> Console Users nav item absent ->
   direct navigation to `/admin/console-users` is blocked or shows a
   not-authorized state.
5. `url-pairs.spec.ts`: navigate to `/admin/url-pairs` -> paginate -> (as admin)
   open the disable confirmation dialog.
6. `handlers.ts` mocks the admin listener's endpoints — the `/admin/api/v1/*`
   route->command surface (auth, analytics, url-pairs, visitor/fingerprint/ip,
   console-users, audit-log, exports, settings) from ADR 0004 §7 — covering every
   endpoint introduced across tasks 01.0–08.0. The authoritative endpoint list is
   the ADR 0004 §7 table (the planned `04-admin-api-contract.md` is not written).

## Constraints

- e2e specs are smoke tests, not exhaustive coverage — deep functional coverage
  lives in each task's own frontend unit tests (tasks 01.0–08.0's test subtasks).
- Frontend tests stay decoupled from CMake/CTest (their own npm scripts, run as
  separate CI jobs — subtask 02; ADR 0004 §13).

## Success criteria

- [ ] `npm run test` runs the full Vitest suite from every task.
- [ ] `npm run e2e` runs all four e2e specs headless.
- [ ] `handlers.ts` has a mock handler for every `/admin/api/v1/*` endpoint in the
      ADR 0004 §7 mapping.
- [ ] All five package scripts (`build`, `lint`, `typecheck`, `test`, `e2e`)
      succeed against the finished codebase.
