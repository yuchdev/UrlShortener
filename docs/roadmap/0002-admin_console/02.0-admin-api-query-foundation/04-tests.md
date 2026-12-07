# 04 - Tests

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent task:** 02.0 Admin API Query Foundation
**State:** ✅ Complete
**Depends on:** 01, 03
**Blocks:** none

## Objective

Cover the query primitives (backend) and the hooks/table component (frontend)
built in subtasks 01-03, and lock in the common error-format contract every
later admin route relies on. Backend admin tests follow
`register_labeled_cpp_tests` with the `admin__<stem>` target prefix
([ADR 0004 §13](/docs/adr/0004-admin-console-reconciliation.md)).

## Files to add

Frontend:

```text
web/admin/src/hooks/usePagination.test.ts
web/admin/src/hooks/useSearchParamsState.test.ts
web/admin/src/components/tables/PaginatedTable.test.tsx
```

Backend (snake_case, numeric prefix; listed in `ADMIN_UNIT_SOURCES` /
`ADMIN_INTEGRATION_SOURCES`; target = `admin__<stem>`):

```text
tests/unit/admin/10_page_request_test.cpp
tests/unit/admin/11_time_range_test.cpp
tests/unit/admin/12_admin_filter_parser_test.cpp
tests/unit/admin/13_admin_query_translator_test.cpp
tests/integration/admin/02_admin_api_error_format_test.cpp
```

## Requirements

1. `admin__10_page_request_test` covers default values, valid overrides, invalid
   `page`/`page_size`, and the `page_size` cap at 500 (capped, not rejected).
2. `admin__11_time_range_test` covers valid ranges for each bucket
   (`hour|day|week`), timezone handling, rejection of `minute`, and rejection of
   impossible / over-366-day ranges with `invalid_request`.
3. `admin__12_admin_filter_parser_test` covers each field of the reconciled
   shared vocabulary (including absent/malformed values); asserts there is no
   `ips:read_full`/`bot_status` field.
4. `admin__13_admin_query_translator_test` covers pagination/sort/filter ->
   `link.list` `args_builder` mapping, the `sort_by` allowlist (bad value ->
   `invalid_request`), and the result `items`/`total` -> `PageResponse` mapping.
5. `admin__02_admin_api_error_format_test` is an integration test asserting that
   at least one real admin route (the auth endpoints from task 01.0 are
   sufficient, since this task predates any list route) returns the exact
   `{error:{code,message,request_id}}` shape via `makeApiErrorResponse` for an
   **`invalid_request`** case and a `not_authorized` case (and that the
   transport-only `not_authenticated` path uses the same envelope).
6. `usePagination.test.ts` / `useSearchParamsState.test.ts` cover state
   round-tripping through simulated URL search params.
7. `PaginatedTable.test.tsx` covers rendering mocked `PageResponse` data,
   pagination control clicks, and empty/error state rendering.

## Constraints

- These tests must pass before any task 03.0-08.0 subtask builds on this
  foundation - treat this subtask as a hard gate.
- Assert `invalid_request` (not the superseded `validation_error`) everywhere a
  bad field is exercised.

## Verification commands

Frontend, from `web/admin/`:

```bash
npm run lint
npm run typecheck
npm run test
npm run build
```

Backend, from the repo root (build only, never reconfigure the build dir):

```bash
cmake --build cmake-build --target admin__10_page_request_test admin__11_time_range_test admin__12_admin_filter_parser_test admin__13_admin_query_translator_test admin__02_admin_api_error_format_test
ctest --test-dir cmake-build -R "^admin__1|^admin__02_admin_api_error_format_test$" --output-on-failure
```

## Success criteria

- [ ] All `admin__*` backend unit/integration tests pass under CTest.
- [ ] `admin__02_admin_api_error_format_test` passes against the running admin
      router and asserts `invalid_request` + `not_authorized` + the common
      envelope.
- [ ] All frontend unit tests pass under `npm run test`.
- [ ] Query params are demonstrably reflected in URL search params in at least
      one hook test.
- [ ] Every admin API error path exercised uses `makeApiErrorResponse` with the
      reconciled vocabulary (no `validation_error`).
