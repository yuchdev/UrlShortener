# 01 - Frontend App Shell

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent task:** 01.0 React Admin Shell and Safe Login Integration
**State:** ✅ Complete
**Depends on:** none
**Blocks:** 03

## Objective

Scaffold the React + TypeScript + Vite application under `web/admin/` with
its build tooling, provider tree, routing skeleton, base UI primitives, and
layout chrome - everything needed to render a shell page, before any auth
wiring exists. Stack and layout decisions are fixed by the
[plan.md Architecture table](/docs/roadmap/0002-admin_console/plan.md) and
[ADR 0004 §13](/docs/adr/0004-admin-console-reconciliation.md); the seven
planned `0N-*.md` design docs referenced by the pre-reconciliation spec will
not be written (ADR 0004).

## Files to add

```text
web/admin/package.json
web/admin/tsconfig.json
web/admin/vite.config.ts
web/admin/index.html
web/admin/src/main.tsx
web/admin/src/app/App.tsx
web/admin/src/app/router.tsx
web/admin/src/app/providers.tsx
web/admin/src/app/config.ts
web/admin/src/components/layout/AdminLayout.tsx
web/admin/src/components/layout/Sidebar.tsx
web/admin/src/components/layout/TopBar.tsx
web/admin/src/components/ui/Button.tsx
web/admin/src/components/ui/Card.tsx
web/admin/src/components/ui/Input.tsx
web/admin/src/components/ui/Spinner.tsx
web/admin/src/components/ui/EmptyState.tsx
web/admin/src/components/ui/ErrorState.tsx
web/admin/src/pages/DashboardPage.tsx
web/admin/src/pages/SettingsPage.tsx
```

## Requirements

1. React + TypeScript + Vite + TanStack Router/Query + Tailwind, npm (Node 22),
   per the [plan.md Architecture table](/docs/roadmap/0002-admin_console/plan.md).
2. `app/config.ts` fixes the **API origin** as the admin listener itself: the
   SPA is served by `AdminHttpServer` under `/admin`, and every API request
   targets **same-origin** `/admin/api/v1/*` (ADR 0004 §1). There is no separate
   API host and no cross-origin configuration; `apiClient` (subtask 03) uses
   relative `/admin/api/v1/...` paths. Do not introduce an env-configurable API
   base URL that could point at the public `0.0.0.0` listener.
3. Wire TanStack Router (`app/router.tsx`) and register, at minimum,
   `/admin/login`, `/admin/dashboard`, and `/admin/settings` in this subtask;
   later tasks add their own routes. The default post-login route is
   `/admin/dashboard` (wired in subtask 03).
4. Wire TanStack Query in `app/providers.tsx` with conservative stale-time
   defaults (e.g. 30-60s) documented inline; the `['auth','me']` query (subtask
   03) uses a 60s stale time.
5. `Sidebar` renders the full main navigation structure for the milestone's
   pages (Dashboard, Analytics Overview, URL Pairs, Visitor Profiles,
   Fingerprints, IP Addresses, Referrers, Console Users, Audit Log, Settings);
   items for pages that do not exist yet may link to placeholder routes.
   Role-based visibility gating (hiding `Console Users` for read-only users)
   happens in subtask 03.
6. `TopBar` renders: global time range selector, timezone selector (Local/UTC),
   environment label, logged-in username, role badge, and logout button. The
   username / role badge / logout wiring is completed in subtask 03; this
   subtask lays out the static structure only.
7. `Button`, `Card`, `Input`, `Spinner`, `EmptyState`, `ErrorState` are
   Tailwind-based internal component wrappers (do not use a third-party
   component library directly in pages).
8. `web/admin/package.json` is buildable with `npm ci && npm run build`
   producing `web/admin/dist/` (the SPA root `AdminStaticAssetsHandler` serves,
   ADR 0004 §1). Final `build`/`dev`/`preview` script wiring is finalized in
   task 09.0, but `npm run build` must already work after this subtask.

## Constraints

- Keep chart-library-specific and API-specific code out of this subtask - it is
  layout/scaffolding only. **No** auth state, fetch logic, token, or
  `permissions[]` handling here; all of that lands in subtask 03 and is derived
  **only** from `GET /admin/api/v1/auth/me` (never `localStorage`), where
  `permissions[]` is a role-derived **UI hint**, not a security boundary
  (ADR 0004 §2, §5).
- `DashboardPage` and `SettingsPage` here are placeholder shells (e.g. a `Card`
  with "Coming soon") - real content lands in tasks 03.0 and 08.0.

## Verification commands

Run from `web/admin/` (decoupled from CMake/CTest, ADR 0004 §13):

```bash
npm ci
npm run lint
npm run typecheck
npm run build
```

## Success criteria

- [ ] `cd web/admin && npm ci && npm run build` succeeds and emits
      `web/admin/dist/`.
- [ ] `npm run lint` and `npm run typecheck` pass.
- [ ] The app renders `AdminLayout` with `Sidebar` and `TopBar` around a routed
      page outlet.
- [ ] `Sidebar` lists every top-level nav item for the milestone.
- [ ] `TopBar` renders all required elements (time range, timezone, environment,
      username placeholder, role badge placeholder, logout button).
- [ ] No auth, API-fetching, or `permissions[]` logic exists in this subtask's
      files; the only API origin referenced is same-origin `/admin/api/v1/*`.
