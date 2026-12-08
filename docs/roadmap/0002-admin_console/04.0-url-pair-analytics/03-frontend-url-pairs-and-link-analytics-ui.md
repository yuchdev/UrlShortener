# 03 - Frontend URL Pairs and Link Analytics UI

> Amended 2026-12-02 per ADR 0004 and the Task 04.0 threat model (T-157..T-166).

**Parent task:** 04.0 URL Pair List and URL Pair Analytics
**State:** ✅ Complete
**Depends on:** the route/JSON shapes fixed in 01 and 02 (can be built against
this spec in parallel while the backend is in progress — all shapes are pinned
here)
**Blocks:** 04

## Objective

Extend the existing minimal `UrlPairsPage` and add `LinkAnalyticsPage` and
`LinkDetailPage` under `web/admin/` (React + TypeScript + Vite + TanStack
Router/Query/Table + ECharts + Tailwind, npm / Node 22), including the admin-only
disable action with a confirmation dialog. Links are addressed by **slug**
throughout. Reuse the shipped foundation: `components/tables/PaginatedTable.tsx`,
`components/analytics/MetricCard.tsx`, `components/charts/TimeSeriesChart.tsx`,
`auth/PermissionGate.tsx`, `api/apiClient.ts` (CSRF attached automatically),
`hooks/useUrlPairs.ts`, `model/urlPairs.ts`, and `pages/UrlPairsPage.tsx` (the
minimal list to extend).

## Files to add / modify

```text
web/admin/src/pages/UrlPairsPage.tsx                 # extend: add Actions column + disable flow
web/admin/src/api/urlPairsApi.ts                     # add PATCH disable mutation
web/admin/src/api/linkAnalyticsApi.ts
web/admin/src/model/linkAnalytics.ts
web/admin/src/pages/LinkAnalyticsPage.tsx
web/admin/src/pages/LinkDetailPage.tsx
web/admin/src/components/analytics/UrlPairSummaryCard.tsx
web/admin/src/components/analytics/ReferrerTable.tsx
web/admin/src/components/analytics/RecentRedirectEventsTable.tsx
web/admin/src/components/analytics/DisableUrlPairDialog.tsx
```

## Endpoints consumed (admin listener, loopback)

```text
GET   /admin/api/v1/url-pairs                       (subtask 01)
GET   /admin/api/v1/url-pairs/{slug}                (subtask 01)
PATCH /admin/api/v1/url-pairs/{slug}  {enabled:false}   disable (subtask 01)
GET   /admin/api/v1/analytics/links                 (subtask 02)
GET   /admin/api/v1/analytics/links/{slug}          (subtask 02)
GET   /admin/api/v1/analytics/links/{slug}/timeseries
GET   /admin/api/v1/analytics/links/{slug}/referrers
GET   /admin/api/v1/analytics/links/{slug}/visitors
GET   /admin/api/v1/analytics/links/{slug}/events   (analytics.link_events — no client_id_hash)
```

## Requirements

1. **`UrlPairsPage`** (`/admin/url-pairs`) extends the shipped page: the existing
   columns (`Short code`, `Target URL`, `Status`, `Redirects`, `Last redirect`,
   `Created`, `Updated`) plus a new `Actions` column. Target URL and slug stay
   **text** (never an anchor — they are untrusted user input). `Unique Visitors`
   is **not** a column here (it is an analytics column on `LinkAnalyticsPage`).
2. **Row actions:** View analytics (→ `/admin/analytics/links/{slug}`), Copy short
   code (already present), optionally **Open short link**, and **Disable**
   (admin-only).
   - **Open short link** is offered **only** when the public origin is derivable
     from a trusted source — the `short_url` the server builds from
     `SHORTENER_BASE_DOMAIN` (surfaced to the SPA via `system.info`/config), never
     a blindly-trusted per-row server string and never the untrusted target URL.
     It opens in a new tab with `rel="noopener noreferrer"`, never auto-navigates
     the current tab and never prefetches. If a trusted origin is unavailable,
     show **copy-only** (no open affordance).
   - **No Edit/Delete** MVP action (subtask 01 implements only disable; delete is
     out of scope). Target URL and slug are rendered **read-only** anywhere they
     appear (no edit form for them).
3. **Disable flow (T-160, T-165).**
   - Behind `PermissionGate permission="url_pairs:write"` — a read-only user sees
     **no** disable control. The gate is UX only; the server is authoritative
     (contract C2).
   - A **confirmation dialog** (`DisableUrlPairDialog`) that **names the slug**
     being disabled.
   - **Double-submit protected:** the confirm button is disabled while the
     mutation is in flight.
   - **No optimistic state change:** the row flips to `disabled` **only after the
     server confirms**; on success, invalidate the `['urlPairs', ...]` query so
     the list refetches and shows the server truth. On error, render
     `error.code`/`error.message` from the shared envelope verbatim (contract C4),
     leaving the row unchanged.
   - CSRF `X-CSRF-Token` is attached automatically by `apiClient` (task 01.0); the
     dialog/gate add no auth logic.
4. **`LinkAnalyticsPage`** (`/admin/analytics/links`) uses `PaginatedTable` with
   columns `Short code (slug), Target URL, Created, Redirects, Unique Visitors,
   Unique IPs, Unique Fingerprints, Last redirect, Suspicious %, Status`, backed
   by `analytics.links`. Distinct/suspicious columns may render `0` until Tasks
   05.0/06.0 populate them — render the value as-is.
5. **`LinkDetailPage`** (`/admin/analytics/links/{slug}`) sections:
   - identity header (`UrlPairSummaryCard`) — slug and target URL as text;
   - metric cards + redirect timeline (reuse `MetricCard` / `TimeSeriesChart` over
     `.../timeseries`);
   - referrers table (`ReferrerTable` over `.../referrers`);
   - visitor profiles table (over `.../visitors`) — masked rows only;
   - recent redirect events (`RecentRedirectEventsTable` over `.../events`).
   - It **refetches before showing any edit affordance** (T-166): `link.update`
     carries no optimistic-concurrency precondition, so the UI loads current
     state fresh rather than editing stale data (last-write-wins is accepted).
6. **Text-only rendering of attacker-controlled strings (T-160).**
   `RecentRedirectEventsTable` and `ReferrerTable` render `user_agent`,
   `referrer`, and `domain` as **plain text** — no `dangerouslySetInnerHTML`, and
   no `href` built from `referrer` (or from the target URL) without scheme
   allowlisting (not done this Task). The events body never contains
   `client_id_hash` (subtask 02); "unique visitor" figures are server-computed
   counts, not identifier lists.
7. **Query keys:** `['urlPairs', filters, pagination]`,
   `['analytics', 'links', filters, pagination]`,
   `['analytics', 'link', slug]`, `['analytics', 'link', slug, 'events', params]`.

## Constraints

- The frontend never reconstructs server-masked data and never switches on error
  codes; it renders `error.code`/`error.message` from the shared envelope
  (contract C4). Addressing is by slug — no numeric `id` in any URL or query key.
- `PermissionGate` hides mutation controls but is **not** a security boundary; the
  backend remains the sole authority (contract C2/C6).

## Verification commands

```bash
cd web/admin && npm run lint && npm run typecheck && npm run test && npm run build
cd web/admin && npm run e2e
```

## Success criteria

- [ ] URL pairs list is paginated and searchable by slug/target, addresses links
      by slug, and renders target/short URLs as text.
- [ ] Link analytics detail page renders real data from the timeseries,
      referrers, visitors, and events endpoints; the events table shows no
      `client_id_hash`.
- [ ] Admin sees and can use the disable action behind a slug-named confirmation
      dialog that is double-submit protected and non-optimistic; a read-only user
      does not see it.
- [ ] A row whose `user_agent` is `<img src=x onerror=alert(1)>` renders as
      visible text (no DOM script node); an "Open short link" control, when shown,
      carries `rel="noopener noreferrer"` and does not change `window.location`.
- [ ] `npm run lint|typecheck|test|build` all pass.
