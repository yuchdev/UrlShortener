# 03 - Frontend Table and Filter Components

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent task:** 02.0 Admin API Query Foundation
**State:** ✅ Complete
**Depends on:** 02
**Blocks:** 04

## Objective

Build the generic `PaginatedTable` and the shared filter-bar / date-range UI
every later list and analytics page renders through, so table behavior
(sorting, pagination, loading/empty/error states, column visibility) is
implemented once.

## Files to add

```text
web/admin/src/components/tables/PaginatedTable.tsx
web/admin/src/components/tables/TableToolbar.tsx
web/admin/src/components/tables/ColumnVisibilityMenu.tsx
web/admin/src/components/analytics/DateRangePicker.tsx
web/admin/src/components/analytics/GlobalFilterBar.tsx
```

## Requirements

1. `PaginatedTable` is built on TanStack Table + TanStack Virtual and supports:

   ```text
   server-side pagination, server-side sorting, server-side filtering,
   loading state, empty state, error state, column visibility,
   row click action, compact density, copy ID action
   ```

2. `TableToolbar` hosts the search input (via `useDebouncedValue`), the column
   visibility trigger, and the row-density toggle.
3. `ColumnVisibilityMenu` persists per-table column visibility (component state
   or `localStorage`, project's choice) and is driven by `PaginatedTable`'s
   column definitions.
4. `DateRangePicker` and `GlobalFilterBar` implement the shared top-bar filter
   model: the global time range (bucket `'hour' | 'day' | 'week'`, **no**
   `'minute'`) + timezone selector, plus the shared filter fields from
   `model/filters.ts` (subtask 02). Backed by `useDateRange`/
   `useSearchParamsState`. The filter vocabulary is the reconciled set - there
   is **no** full-IP (`ips:read_full`) option and **no** `bot_status` option
   (ADR 0004 §5/§11); IP values rendered by later pages are coarse/masked only.
5. Every empty/error state uses the `EmptyState`/`ErrorState` primitives from
   task 01.0 subtask 01, with page-appropriate copy.

## Constraints

- `PaginatedTable` accepts a `PageResponse<T>` directly - no page should reshape
  API data before handing it to the table.
- Keep TanStack Table/Virtual usage encapsulated inside `PaginatedTable` - pages
  must not import table-library internals directly.
- The frontend renders only what the backend sends; it never reconstructs masked
  data or offers a "show full IP" control (plan.md C5).

## Verification commands

Run from `web/admin/`:

```bash
npm run lint
npm run typecheck
npm run test
npm run build
```

## Success criteria

- [ ] `PaginatedTable` renders mocked `PageResponse` data with working
      pagination controls.
- [ ] Sorting a column updates the `sort_by`/`sort_direction` query state.
- [ ] Loading, empty, and error states render distinct, correct UI.
- [ ] Column visibility toggling hides/shows columns without losing sort/filter
      state.
- [ ] `DateRangePicker` exposes only `hour|day|week` buckets, and
      `GlobalFilterBar` exposes only the reconciled filter fields (no full-IP,
      no `bot_status`), reflecting their state in URL search params.
