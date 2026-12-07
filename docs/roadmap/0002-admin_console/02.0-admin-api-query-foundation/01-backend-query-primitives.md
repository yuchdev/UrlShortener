# 01 - Backend Query Primitives

> Amended 2026-12-02 per ADR 0004 (amend; `AdminCommandBridge`/`AdminQueryError`/`PaginationDto` design replaced).

**Parent task:** 02.0 Admin API Query Foundation
**State:** ✅ Complete
**Depends on:** none
**Blocks:** 04

## Objective

Implement the shared C++ query primitives every admin list/analytics route
parses its query string into and the one translation that turns them into a
`commands::args_builder` call, per
[ADR 0004 §6-7](/docs/adr/0004-admin-console-reconciliation.md): page
request/response, sort spec, time range, filter parsing, and the
query->`args_builder` translation. Failures reuse
`url_shortener::makeApiErrorResponse` and the as-built command error-code ->
HTTP table; there is **no** `AdminQueryError` and **no** `AdminCommandBridge`
mapping layer (both dropped by ADR 0004).

## Files to add

Public headers under `include/url_shortener/admin/query/`; sources under
`src/admin/query/` and `src/admin/http/`; every `.cpp` listed in `sources.cmake`
(snake_case, C++17).

```text
include/url_shortener/admin/query/page_request.hpp
src/admin/query/page_request.cpp
include/url_shortener/admin/query/page_response.hpp
src/admin/query/page_response.cpp
include/url_shortener/admin/query/sort_spec.hpp
src/admin/query/sort_spec.cpp
include/url_shortener/admin/query/time_range.hpp
src/admin/query/time_range.cpp
include/url_shortener/admin/query/admin_filter_parser.hpp
src/admin/query/admin_filter_parser.cpp
include/url_shortener/admin/http/admin_query_translator.hpp
src/admin/http/admin_query_translator.cpp
```

**Dropped from the superseded spec** (do not create): `AdminQueryError.{hpp,cpp}`
(reuse `makeApiErrorResponse`), `src/admin/dto/PaginationDto.{hpp,cpp}`
(`page_response` is the one envelope), `AdminCommandBridge.{hpp,cpp}` (replaced
by `admin_query_translator`, which carries no per-command logic).

## Requirements

### Pagination (`page_request` / `page_response`)

All list routes accept `page`, `page_size`, `sort_by`, `sort_direction`.
Defaults: `page=1`, `page_size=50`, maximum `page_size=500` (above 500 is
**capped, not rejected**), `sort_direction=desc` where appropriate. `page_response`
is the single response envelope reused by every later task (no per-endpoint DTO).

### Time range (`time_range`)

Analytics routes accept `from`, `to`, `bucket`, `timezone`. Accepted buckets are
**`hour`, `day`, `week`** (`minute` is dropped, ADR 0004 §5/§12). `time_range`
validates the range and rejects impossible ranges - `from` after `to`, an
unsupported bucket, or a span over the existing **366-day cap** (matching
`AggregateQueryValidator`) - producing **`invalid_request`** through
`makeApiErrorResponse`.

### Error format

All admin API errors render via `url_shortener::makeApiErrorResponse` using the
as-built command error-code -> HTTP table (`src/commands/error_codes.cpp`):

```json
{ "error": { "code": "invalid_request", "message": "Invalid page_size", "request_id": "req_..." } }
```

The vocabulary is the as-built command codes - an invalid field is
**`invalid_request`** (not `validation_error`) - plus `not_found`,
`slug_conflict`, `reserved_slug`, `invalid_url`, `invalid_slug`,
`not_authorized`, `unsupported`, `busy`, `repository`, `internal_error`, and the
transport-only `not_authenticated`/`csrf_failed` produced by the session
middleware (task 01.0). See
[plan.md - Shared contract C4](/docs/roadmap/0002-admin_console/plan.md).

### Query -> `args_builder` translation (`admin_query_translator`)

The single place that translates the admin API's pagination/filter vocabulary
into a `commands::args_builder` for a registry-backed list command. It carries
**no per-command logic** - it is a mechanical mapping plus the shared error
envelope:

```cpp
/// Translate pagination + filter query params into args for a list command
/// (e.g. "link.list"). Returns false and renders *error via makeApiErrorResponse
/// (code invalid_request) on a bad field; never throws for expected input.
bool toListArgs(const PageRequest& page, const AdminFilter& filter,
                commands::args_builder& out, BeastResponse* error);

/// Build a PageResponse<RawJson> view over a successful list CommandResult:
/// items = result "items", PageResponse.total = result "total".
PageResponse fromListResult(const commands::CommandResult& result);
```

Pagination mapping (plan.md C3): `offset = (page - 1) * page_size`;
`limit = page_size` (`1..500`, same cap as `link.list`); `sort_by -> sort`
(allowed: `created_at`, `slug`, `updated_at`; any other value -> `invalid_request`);
`sort_direction -> order`; `PageResponse.total` = command result `total`.

Filter mapping: `status`, `tag`, `campaign`, `q` (matched against
`short_code`/`target_domain`) are forwarded to the list command's args.
Identity-side filters (`visitor_profile_id`, `fingerprint_id`, `ip_id`,
`referrer_domain`, `risk_level`) are **not** passed to `link.list`; they are
0002-owned parameters the identity/analytics commands (tasks 03.0-05.0) consume.
`ips:read_full` and `bot_status` filter options from the superseded vocabulary
are dropped (ADR 0004 §5/§11).

### Filter parsing (`admin_filter_parser`)

Parse the shared filter vocabulary generically (one parser, not one per
endpoint): `short_code`, `target_domain`, `status`, `tag`, `campaign`, `q`,
`visitor_profile_id`, `fingerprint_id`, `ip_id`, `referrer_domain`,
`risk_level`. Absent fields are omitted; malformed values -> `invalid_request`.

## Constraints

- `page_request`/`page_response`/`time_range`/`admin_query_translator` must be
  reusable by every route adapter added in tasks 03.0-08.0 without per-endpoint
  duplication.
- No error type of its own: every failure path uses `makeApiErrorResponse`.
- The translator never contains command-specific business logic; it maps query
  params to args and the result's `items`/`total` back out.

## Tests (registered in `ADMIN_UNIT_SOURCES`, prefix `admin__`)

- `tests/unit/admin/10_page_request_test.cpp` -> `admin__10_page_request_test`
- `tests/unit/admin/11_time_range_test.cpp` -> `admin__11_time_range_test`
- `tests/unit/admin/12_admin_filter_parser_test.cpp` -> `admin__12_admin_filter_parser_test`
- `tests/unit/admin/13_admin_query_translator_test.cpp` -> `admin__13_admin_query_translator_test`

(Authored in subtask [04](04-tests.md); this subtask leaves them buildable.)

## Success criteria

- [ ] `page_request` parses valid and invalid `page`/`page_size`/`sort_by`/
      `sort_direction` combinations; `page_size` above 500 is **capped**.
- [ ] `time_range` accepts `hour|day|week`, rejects `minute` and impossible/
      over-366-day ranges with `invalid_request`.
- [ ] `admin_filter_parser` parses the full shared vocabulary (no
      `ips:read_full`/`bot_status`).
- [ ] Every admin error path renders the exact `{error:{code,message,request_id}}`
      shape via `makeApiErrorResponse`, with `invalid_request` for a bad field.
- [ ] `admin_query_translator` maps pagination/sort/filter to a `link.list`
      `args_builder` and maps the result's `items`/`total` back into a
      `PageResponse`, with a bad `sort_by` -> `invalid_request`.
