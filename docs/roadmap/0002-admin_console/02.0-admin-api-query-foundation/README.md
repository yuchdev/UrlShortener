# Task 02.0 - Admin API Query Foundation

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ⬜ Not started

## Scope

Build the reusable backend and frontend infrastructure for paginated admin
queries, filters, sorting, and the shared error envelope that every later
analytics/list page depends on. Nothing in this task is user-visible on its own -
it exists so tasks 03.0 through 08.0 do not each reinvent pagination,
time-range parsing, or the table/filter UI.

Per [ADR 0004 §1, §6-7](/docs/adr/0004-admin-console-reconciliation.md), the
`/admin/api/v1/*` routes are **thin route->command adapters** (in the style of
`src/http/handlers/command_handlers.cpp` / `src/http/command_bridge.cpp`): each
percent-decodes the query/body into a `commands::args_builder` object, calls the
registry, and renders with the shared error envelope. This task builds the
**query-param <-> `args_builder` translation** plus the shared error
helper - **not** a per-command `AdminCommandBridge` mapping layer (dropped,
ADR 0004 "Superseded spec promises") and **not** an `AdminQueryError` type
(dropped; failures reuse `url_shortener::makeApiErrorResponse`).

This is the pagination/filter/error-format contract described in
[plan.md - Shared contracts C3 and C4](/docs/roadmap/0002-admin_console/plan.md);
those contracts are authoritative and this task is where they get built.

## Subtasks

| # | Document | Status | Blocks |
|---|----------|--------|--------|
| 01 | [Backend query primitives](01-backend-query-primitives.md) | ✅ Complete | 04 |
| 02 | [Frontend query models and hooks](02-frontend-query-models-and-hooks.md) | ✅ Complete | 03 |
| 03 | [Frontend table and filter components](03-frontend-table-and-filter-components.md) | ✅ Complete (TanStack Virtual not added) | 04 |
| 04 | [Tests](04-tests.md) | ✅ Complete | none |

## Key constraints

- Depends on task 01.0 for the admin listener, the authenticated `apiClient`,
  the session middleware, and the CSRF wiring the frontend query hooks build
  requests through.
- Blocks tasks 03.0 through 08.0: every later list/analytics page uses
  `PageRequest`/`PageResponse`, the query->`args_builder` translation,
  `PaginatedTable`, and the shared error format built here.
- Pagination defaults: `page=1`, `page_size=50`, `page_size` capped at `500`.
- Analytics time-range endpoints accept `from`, `to`, `bucket`
  (`hour|day|week`, **not** `minute`), `timezone`, with the existing 366-day
  range cap (`AggregateQueryValidator`); impossible ranges (`from > to`,
  unsupported bucket, over the cap) are rejected with `invalid_request`.
- All admin API errors use the common `{error:{code,message,request_id}}` format
  from [plan.md - Shared contract C4](/docs/roadmap/0002-admin_console/plan.md);
  the invalid-field code is **`invalid_request`** (not `validation_error`).
- Query params must be reflected in URL search params so filtered views are
  shareable internally.
- Do not re-implement list/filter/sort for links; translate to `link.list`
  ([Milestone 0006 catalog](/docs/commands/README.md)) via the thin adapter.
