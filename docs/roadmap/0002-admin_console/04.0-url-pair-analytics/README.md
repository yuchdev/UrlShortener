# Task 04.0 - URL Pair List and URL Pair Analytics

> Amended 2026-12-02 per ADR 0004 and the Task 04.0 threat model (T-157..T-166).

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ⬜ Not started

## Scope

Implement paginated URL pair browsing (`/admin/url-pairs`) and per-link
analytics detail pages (`/admin/analytics/links`, `/admin/analytics/links/
{slug}`), including the admin-only "disable URL pair" write action. URL pairs
are addressed by **slug** (ADR 0004 §6; 0006 decision D1 — no numeric `id`
arg). The operational list/detail/disable surface is a thin route→command
adapter over the reused `link.list/get/update/enable/disable` commands; the
per-link analytics is the new `analytics.link*` command family. This is part
of the milestone's MVP scope alongside task 03.0 (see
[plan.md - Dependency graph](/docs/roadmap/0002-admin_console/plan.md)).

**Depends on:** task 01.0 (loopback admin listener, session/CSRF, audit write),
task 02.0 (route→command adapter, pagination, error envelope), task 03.0
(`MetricCard`/`TimeSeriesChart`, `admin_analytics_service`,
`IAdminAnalyticsRepository` for reuse by `analytics.link*`).

## Subtasks

| # | Document | Status | Blocks |
|---|----------|--------|--------|
| 01 | [Backend URL pairs CRUD](01-backend-url-pairs-crud.md) | ✅ Complete (PATCH maps to `link.update` only) | 03 |
| 02 | [Backend link analytics](02-backend-link-analytics.md) | ✅ Complete | 03 |
| 03 | [Frontend URL pairs and link analytics UI](03-frontend-url-pairs-and-link-analytics-ui.md) | ✅ Complete (adds an edit form beyond the plan) | 04 |
| 04 | [Tests](04-tests.md) | ✅ Complete | none |

## Execution order

`01 → 02 → 03 → 04`. Subtask 01 owns the new **path-template** and **mutation**
route kinds and the editable-field set that 02 and 03 build on, so it lands
first. Subtask 03 depends on the **route and JSON shapes fixed in 01 and 02**
(pinned in those specs, including the `analytics.link_events` projection and the
PATCH disable body), so the frontend can be built **in parallel** with the
backend (`01 ∥ 03` is safe) against those shapes, with its MSW mocks mirroring
them; integration happens once 01/02 land. Subtask 04 (tests) runs last.

## Key constraints

- Reuses `PaginatedTable`/pagination/filter/error-envelope primitives from
  task 02.0 and `MetricCard`/`TimeSeriesChart` from task 03.0.
- The "disable URL pair" action maps to `link.disable` (`Permission::write`);
  authorization is enforced inside `CommandRegistry::execute`, not the
  adapter, so a read-only (`ControlSet::User`) session is refused with
  `not_authorized` regardless of the frontend (contract C2, C6). The frontend
  confirmation dialog and `PermissionGate` are UX only; the CSRF
  `X-CSRF-Token` header is required on the mutating request (contract C7).
- Every mutating command is audited automatically by
  `admin::PersistentAuditSink` (task 01.0); this task adds no bespoke audit
  writer (contract C7).
- Link detail analytics (referrers, visitor profiles, suspicious %) read as
  `0`/sparse until tasks 05.0/06.0 populate the identity/`tracking_event`
  tables, but the query paths must be correct against real data, not stubbed.
- URL-pair list/detail/disable are backed by reused `link.*` registry
  commands and `analytics.link*` new commands; there is **no**
  `UrlPairsAdminRepository`, **no** controller business logic, and no direct
  storage access for links (ADR 0004 §6, §7).
- The console-editable fields are exactly what `link.update` accepts — `enabled`,
  `expires_at`, `tags`, `metadata`, `campaign`. **`target_url`, `redirect_type`,
  and the slug are immutable** through the console (T-164); enable/disable map to
  `link.enable`/`link.disable`. Delete/restore are **out of scope** here (the
  write promise is disable); `link.delete`/`link.restore` stay reachable via
  CLI/TUI.
- The per-link recent-events route is the new `analytics.link_events` command
  (exact-slug scope, **no `client_id_hash`** in the projection), **not**
  `db.rows` — see subtask 02 (T-158/T-159).
