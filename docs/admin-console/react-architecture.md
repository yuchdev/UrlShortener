# React Frontend Architecture

The admin console frontend is a single-page application built with React 19,
TypeScript, and Vite. It lives in `web/admin/` and is decoupled from the C++
build: its own npm scripts handle development, testing, and production builds.
The public tracker bundle is a separate project in `web/tracker/`.

For design rationale see
[plan.md Architecture](../roadmap/0002-admin_console/plan.md) and
[ADR 0004 §13](../adr/0004-admin-console-reconciliation.md#13-code-layout-and-tests).

## Stack

| Concern | Library | Version |
|---|---|---|
| Framework | React | 19.x |
| Language | TypeScript | 6.x |
| Build / dev server | Vite (`@vitejs/plugin-react`) | 8.x |
| Client-side routing | TanStack Router | 1.x |
| Server-state / caching | TanStack Query | 5.x |
| Data tables | TanStack Table | 9.x |
| Charts | Apache ECharts (via `echarts` npm package) | 6.x |
| Response validation | Zod | 4.x |
| Styling | Tailwind CSS (`@tailwindcss/vite`) | 4.x |
| Unit testing | Vitest + React Testing Library + MSW | 5.x / 16.x / 3.x |
| End-to-end testing | Playwright | 1.x |

Exact versions are pinned in `web/admin/package.json`; Node.js 22 or newer is
required (`engines.node`).

ECharts is tree-shaken (only the modules registered in
`components/charts/echartsCore.ts`), lazy-loaded in its own chunk, and renders
to canvas (no inline HTML). Every chart has a data-table alternative for
accessibility. The page is served under a strict Content Security
Policy (`script-src 'self'; style-src 'self'`, no inline scripts or styles),
so the build emits everything as external same-origin files under `/admin/`
(`base: '/admin/'`, no inlined assets).

## npm scripts

`web/admin/package.json`: `dev` (`vite`), `build` (`tsc -b && vite build`),
`preview` (`vite preview`), `lint` (`eslint .`), `typecheck`
(`tsc -b --noEmit`), `test` (`vitest run`), `test:watch` (`vitest`), `e2e`
(`playwright test`), `e2e:install` (`playwright install chromium`).

`web/tracker/package.json`: `build` (`tsc --noEmit && vite build`), `lint`,
`typecheck` (`tsc --noEmit`), `test` (`vitest run`).

## Directory layout

```text
web/admin/
├── src/
│   ├── api/              # API client, per-domain API modules, Zod response schemas
│   │   ├── apiClient.ts  # The one fetch wrapper; CSRF header, error envelope
│   │   ├── authApi.ts    # login / logout / auth/me
│   │   ├── analyticsApi.ts, linkAnalyticsApi.ts
│   │   ├── urlPairsApi.ts
│   │   ├── identityApi.ts, visitorProfilesApi.ts, fingerprintsApi.ts, ipsApi.ts
│   │   ├── auditLogApi.ts
│   │   ├── consoleUsersApi.ts
│   │   ├── exportsApi.ts
│   │   ├── queryApi.ts      # Shared query helpers (paged, time-range)
│   │   ├── queryKeys.ts     # TanStack Query key factory
│   │   └── *Schemas.ts, schemas.ts   # Zod schemas of the responses
│   ├── app/              # App.tsx, providers.tsx, router.tsx (route tree),
│   │                     # navigation.ts, paths.ts, config.ts (API prefix)
│   ├── auth/             # AuthProvider, useAuth, ProtectedRoute, PermissionGate,
│   │                     # LoginForm, SessionStatus
│   ├── model/            # Types and pure logic (pagination, filters, time range,
│   │                     # export jobs, link edit rules, ...)
│   ├── hooks/            # useSearchParamsState, usePagination, useFilters,
│   │                     # useDateRange, usePagedQuery, useTimeRangeQuery, and the
│   │                     # per-page data hooks (useUrlPairs, useAuditLog, ...)
│   ├── components/
│   │   ├── admin/        # AdminOnlyPage, console-user dialogs, RoleBadge,
│   │   │                 # ExportButton / ExportDialog / ExportForm
│   │   ├── analytics/    # MetricCard, AnalyticsOverviewFrame, DateRangePicker,
│   │   │                 # GlobalFilterBar, RiskBadge, link edit/enable controls,
│   │   │                 # referrer and recent-event tables
│   │   ├── audit/        # AuditLogTable, AuditFilterBar
│   │   ├── charts/       # EChartsCanvas, TimeSeriesChart, TopListCard, ChartFrame
│   │   ├── identity/     # IdentityListView, IdentityDetailFrame,
│   │   │                 # IdentityFilterBar, RelatedSection
│   │   ├── layout/       # AdminLayout, Sidebar, TopBar
│   │   ├── privacy/      # PrivacyNotice, MaskedIp, SurrogateId, SensitiveValue
│   │   ├── tables/       # PaginatedTable, TableToolbar, ColumnVisibilityMenu
│   │   └── ui/           # Button, Card, ConfirmDialog, DebouncedInput,
│   │                     # EmptyState, ErrorState, UntrustedText, ...
│   ├── pages/            # One file per page; see screens.md
│   ├── test/             # Test helpers and MSW handlers
│   └── main.tsx          # Entry point
├── e2e/                  # Playwright specs and global-setup.ts
├── index.html
├── playwright.config.ts
├── vite.config.ts
├── vitest.config.ts
└── package.json
```

## API client

`src/api/apiClient.ts` is the only module that calls `fetch`. It:

- Uses relative URLs under the compile-time prefix `/admin/api/v1`
  (`src/app/config.ts`) with `credentials: 'same-origin'`; there is no
  configurable API host.
- Sets `Content-Type: application/json` and sends the `X-CSRF-Token` header on
  every `POST`/`PATCH`/`PUT`/`DELETE`. The token is kept in that module's
  memory only.
- Parses the common `{"error":{"code","message","request_id"}}` envelope into
  a typed `ApiError` and reports `401` responses so the auth layer can drop
  the session.
- Never stores credentials or tokens in `localStorage`/`sessionStorage`.

Auth state is held in memory only (`AuthProvider` context); it is read from
`GET /admin/api/v1/auth/me` on application load.

## Routing

TanStack Router is used for client-side routing, with the route tree in
`src/app/router.tsx` and the basepath `/admin`. `/admin` redirects to
`/admin/dashboard`; `/admin/login` renders outside the layout; every other
route sits behind `ProtectedRoute` inside `AdminLayout`. Routes are URL-first:
pagination, filters, sort, date range, bucket, and timezone are stored in URL
search params via `useSearchParamsState`. The global time range (`range`,
`from`, `to`, `bucket`, `tz`) is carried from page to page. Navigating or
refreshing preserves the view state. See [screens.md](screens.md) for the
route list.

## State management

TanStack Query handles all server state. There is no global store; every page
fetches its own data with the query key factory from `src/api/queryKeys.ts`.
Mutations show nothing as changed until the server has confirmed and the
affected queries have been refetched (no optimistic updates).

## Permission gating

`PermissionGate` (`src/auth/`), `AdminOnlyPage` (`src/components/admin/`) and
`useAuth` hide or disable controls the current role cannot use. The Admin-only
pages and their navigation entries all follow the single hint
`console_users:manage`. The backend is the authoritative authorization
boundary; the UI permission mapping is a derived hint from the `permissions[]`
array returned by `auth.me`.
See [security-and-privacy.md](security-and-privacy.md#roles-and-permissions).

## Public tracker (`web/tracker/`)

A separate, minimal bundle that collects a ThumbmarkJS fingerprint and sends it
to `POST /api/v1/tracking/fingerprint`. It is built and tested independently
(`npm run build` / `npm test` in `web/tracker/`) but **not deployed** in this
milestone: the server serves no tracker asset and no public page embeds it.
See [fingerprinting.md](fingerprinting.md#public-tracker-bundle).
