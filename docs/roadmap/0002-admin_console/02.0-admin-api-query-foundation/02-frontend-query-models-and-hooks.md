# 02 - Frontend Query Models and Hooks

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent task:** 02.0 Admin API Query Foundation
**State:** ✅ Complete
**Depends on:** none (parallel with subtask 01; the two integrate only through
the shared DTO shapes fixed by
[ADR 0004 §6-7](/docs/adr/0004-admin-console-reconciliation.md))
**Blocks:** 03

## Objective

Implement the frontend-side pagination/filter/date-range models and the hooks
that keep query state (page, filters, date range, debounced search text)
synchronized with URL search params, matching the backend primitives from
subtask 01.

## Files to add

```text
web/admin/src/model/pagination.ts
web/admin/src/model/filters.ts
web/admin/src/model/analytics.ts
web/admin/src/api/schemas.ts
web/admin/src/hooks/usePagination.ts
web/admin/src/hooks/useSearchParamsState.ts
web/admin/src/hooks/useDateRange.ts
web/admin/src/hooks/useDebouncedValue.ts
```

## Requirements

1. `model/pagination.ts` defines `PageRequest`/`PageResponse<T>` matching the
   backend `page_request`/`page_response` shape exactly:

   ```ts
   export interface PageRequest {
     page: number;
     page_size: number;
     sort_by?: string;
     sort_direction?: 'asc' | 'desc';
   }

   export interface PageResponse<T> {
     items: T[];
     total: number;
     page: number;
     page_size: number;
   }
   ```

   (Mirror the backend envelope field-for-field; if the backend emits a nested
   `pagination` object instead, match that - the two must be byte-compatible,
   confirmed by the Zod schema in requirement 3.)
2. `model/analytics.ts` defines the time-range model with bucket vocabulary
   **`'hour' | 'day' | 'week'`** (no `'minute'`), `from`, `to`, `timezone`,
   matching `time_range` (ADR 0004 §5/§12).
3. `model/filters.ts` defines the shared filter vocabulary matching
   `admin_filter_parser`: `short_code`, `target_domain`, `status`, `tag`,
   `campaign`, `q`, `visitor_profile_id`, `fingerprint_id`, `ip_id`,
   `referrer_domain`, `risk_level` (no `ips:read_full`-driven field, no
   `bot_status`).
4. `api/schemas.ts` provides Zod schemas for `PageResponse`, the error envelope
   `{error:{code,message,request_id}}` (codes include `invalid_request`,
   `not_authenticated`, `csrf_failed`), and the shared filter model, used to
   validate key responses in development/test mode only.
5. `useSearchParamsState` is a generic hook syncing arbitrary typed state to URL
   search params; `usePagination` and `useDateRange` build on it, not as
   independent implementations.
6. `useDebouncedValue` debounces free-text filter input (e.g. short-code search)
   before it reaches a query key.
7. Demonstrate the React Query key convention (hierarchical, stable,
   filters/pagination included in the key) in at least one example hook so later
   tasks copy a correct pattern.

## Constraints

- Do not duplicate the pagination/filter/bucket shape definitions per feature
  module - every later `*Api.ts` imports from here.
- Keep Zod validation dev/test-only (do not pay parsing cost in production
  builds).
- The error-code union must include the transport-only `not_authenticated` /
  `csrf_failed` so the client can route a `401` to `anonymous` auth state.

## Verification commands

Run from `web/admin/`:

```bash
npm run lint
npm run typecheck
npm run test
npm run build
```

## Success criteria

- [ ] `PageRequest`/`PageResponse<T>` match the backend envelope exactly
      (Zod round-trip over a known-good and known-bad fixture).
- [ ] The analytics bucket type is `'hour' | 'day' | 'week'` with no `'minute'`.
- [ ] `useSearchParamsState` round-trips typed state through URL search params.
- [ ] `usePagination` and `useDateRange` persist page/filter state across a
      simulated navigation in a unit test.
- [ ] `useDebouncedValue` delays updates by the configured interval.
- [ ] The error-envelope schema accepts `invalid_request`, `not_authenticated`,
      and `csrf_failed`.
