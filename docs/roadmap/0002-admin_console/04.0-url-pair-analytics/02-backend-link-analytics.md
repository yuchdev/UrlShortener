# 02 - Backend Link Analytics

> Amended 2026-12-02 per ADR 0004 and the Task 04.0 threat model (T-157..T-166).

**Parent task:** 04.0 URL Pair List and URL Pair Analytics
**State:** ✅ Complete
**Depends on:** task 02.0 (adapter/pagination/template routes from subtask 01),
task 03.0 (`analytics_commands` file, `admin_analytics_service`,
`IAdminAnalyticsRepository`)
**Blocks:** 03

## Objective

Add the per-link analytics registry commands backing `/admin/analytics/links` and
the link detail page: the rich per-row list, a detail summary, a timeseries, a
referrer breakdown, associated visitors, and the per-link **recent redirect
events** read. Redirect counts and timeseries come from the shipped analytics
(`link.stats` / `IClickEventRepository::GetAggregateStats`); referrer,
distinct-visitor, and risk aggregates come from `IAdminAnalyticsRepository`
(owned by task 03.0). There is **no** `LinkAnalyticsController`, **no**
`LinkAnalyticsDto`, and **no** bespoke redirect-event storage; these are registry
commands + thin template routes.

**Events-route change (T-158/T-159).** The events route is **no longer**
`db.rows {table:"click_events", q:slug}`. As-built, `db.rows` scopes `click_events`
by the free-text `q`, which is a case-insensitive substring over `slug` **OR**
`domain` (`ClickEventQuery::text`), so the detail page for slug `ab` would return
events for `abc`, `xabz`, and any link whose domain contains `ab`; and
`ClickEventsTableSource` always emits the stable `client_id_hash`. Both violate
the Task threat model. The events route is therefore a **new dedicated command**,
`analytics.link_events`, that filters by **exact** slug through
`ClickEventQuery::slug` and projects a masked event set **without**
`client_id_hash`.

## Files to add / modify

```text
include/url_shortener/storage/i_admin_analytics_repository.hpp  # add batch-by-slug + per-link referrer/visitor reads
src/storage/inmemory/...  src/storage/sql/...                   # implement the new port methods (zero-state until 05.0/06.0)
src/admin/commands/analytics_commands.hpp   # created by task 03.0; add the analytics.link* descriptors
src/admin/commands/analytics_commands.cpp   # add handlers (incl. analytics.link_events)
src/admin/service/admin_analytics_service.hpp/.cpp  # created by task 03.0; add per-link read methods
src/admin/commands/admin_command_registration.cpp   # register the new descriptors
src/admin/http/admin_command_endpoints.cpp          # register the template routes below
```

All new descriptors live in the ADR-named `analytics_commands.{hpp,cpp}`
alongside `analytics.overview` (ADR 0004 §13 names a single analytics descriptor
file). Every touched `.cpp` must be in `ADMIN_SOURCES` in `sources.cmake`.

## New commands (ADR 0004 §6, dotted groups outside the 0006 namespaces)

| Command | Perm | Kind | Args (ArgSpec) | Result shape (keys) |
|---|---|---|---|---|
| `analytics.links` | `read` | sync | `link.list` filters + `from?`,`to?` (epoch s) | `{items:[{slug,url,created_at,redirects,unique_visitors,unique_ips,unique_fingerprints,last_redirect,suspicious_pct,status}], offset,limit,total}` |
| `analytics.link` | `read` | sync | `slug`,`from?`,`to?` | `{slug,url,status,created_at,updated_at,redirects,unique_visitors,unique_fingerprints,unique_ips,suspicious_pct,last_redirect}` |
| `analytics.link_timeseries` | `read` | sync | `slug`,`from?`,`to?`,`bucket?`(`hour|day|week`) | `{buckets:[{bucket_start,count}]}` |
| `analytics.link_referrers` | `read` | sync | `slug`,`from?`,`to?`,`offset?`,`limit?` | `{items:[{referrer,count}], offset,limit,total}` |
| `analytics.link_visitors` | `read` | sync | `slug`,`offset?`,`limit?` | `{items:[{visitor_id_hash,first_seen_at,last_seen_at,redirect_count,risk_level}], offset,limit,total}` |
| `analytics.link_events` | `read` | sync | `slug`,`from?`,`to?`,`status_code?`,`offset?`,`limit?` | `{items:[{event_id,occurred_at,status_code,domain,referrer,user_agent}], offset,limit,total}` |

## Admin route mapping (ADR 0004 §7, amended)

| Admin route | Kind | Command |
|---|---|---|
| `GET /admin/api/v1/analytics/links` | list | `analytics.links` |
| `GET /admin/api/v1/analytics/links/{slug}` | template (object) | `analytics.link` |
| `GET /admin/api/v1/analytics/links/{slug}/timeseries` | template (object) | `analytics.link_timeseries` |
| `GET /admin/api/v1/analytics/links/{slug}/referrers` | template (list) | `analytics.link_referrers` |
| `GET /admin/api/v1/analytics/links/{slug}/visitors` | template (list) | `analytics.link_visitors` |
| `GET /admin/api/v1/analytics/links/{slug}/events` | template (list) | `analytics.link_events` |

All six are registered through subtask 01's template-route kinds; the `{slug}`
segment is decode-once validated against `isValidSlug` before dispatch, and every
route counts against the per-session **read** rate limit (the list budget from
task 02.0 — object and list template routes alike).

## Requirements

1. **`analytics.links` rows, one pass (T-154 must not get worse).** A list row
   combines three sources without any per-row query:
   - `slug`, `url`, `created_at`, `status`, and `redirects` / `last_redirect`
     come from `link.list`'s existing per-item `stats` (`total_redirects`,
     `last_accessed_at`) — the same single lister pass that backs the url-pairs
     list. These are **lifetime** counts (the list view is not range-windowed);
     range-windowed redirect numbers live on the detail commands (`analytics.link`,
     `.link_timeseries`), which address a single slug and so cost one
     `GetAggregateStats` call.
   - `unique_visitors`, `unique_ips`, `unique_fingerprints`, and `suspicious_pct`
     come from **one** batch-by-slug call keyed by the page's slugs (requirement
     2), not N per-row calls and not a second whole-store scan.
2. **New batch read on `IAdminAnalyticsRepository` (cross-component, below).**
   Add a single batched method, described as
   `distinctIdentityCountsBySlug(range, const std::vector<std::string>& slugs,
   std::map<std::string, IdentityCounts>* out, std::string* error)`, plus a
   matching `riskCountsBySlug(...)` (or one combined per-slug-counts method). It
   returns the whole page's counts in one call, reading the **zero-state**
   (`0` for every slug) until Tasks 05.0/06.0 populate the identity/`tracking_event`
   tables — the real stored value, never a hardcoded placeholder. Implement in the
   in-memory adapter (fixture-settable) and the SQL adapter (zero-state until
   migration `007_admin_identity`). The existing single-range methods are
   unchanged.
3. **`analytics.link`** returns the detail summary for one slug (same field
   semantics as a single `analytics.links` row plus `updated_at`); its redirect
   counts honor `from?`/`to?` via `GetAggregateStats` (one call, single slug).
4. **`analytics.link_timeseries`** sources buckets from
   `IClickEventRepository::GetAggregateStats` time buckets via `link.stats`
   semantics; `bucket` accepts **`hour|day|week`** only (`minute` dropped, ADR
   0004 §5/§12) with the existing 366-day range cap (`AggregateQueryValidator`);
   an out-of-range field → `invalid_request`.
5. **`analytics.link_referrers`** and **`analytics.link_visitors`** read from
   `IAdminAnalyticsRepository` (referrer breakdown; associated masked visitor
   summaries) scoped to the exact slug, paginated via the shared `offset`/`limit`.
   Visitor rows are **masked** (hash-only identifiers; `visitor_id_hash`, coarse
   timestamps/counts, `risk_level`) per ADR 0004 §11; no raw identifier or IP.
6. **`analytics.link_events` (new; T-158, T-159).** Backed by
   `IClickEventRepository::ListEvents` with `ClickEventQuery::slug` set to the
   **exact** route slug (never `text`/`q`), so no other link's events appear.
   - Paging: shared `offset`/`limit` wire format; `limit` clamped to
     `kMaxClickEventPageSize` (500); `total` is the pre-paging match count.
   - Ordering: `occurred_at` descending (newest first); the only sort available
     on this route — no client-chosen sort column (the route does not expose one).
   - Optional filters: `from?`/`to?` (UTC epoch seconds, half-open; the usual
     366-day span cap) and `status_code?` (exact). No free-text filter.
   - **Projection (exactly these keys):** `event_id`, `occurred_at`,
     `status_code`, `domain`, `referrer`, `user_agent`. **`client_id_hash` is
     omitted** for every role (it is a stable cross-link HMAC; returning it would
     let any read session correlate one visitor across links — the capability ADR
     §11 reserves for the masked `visitor.*` commands, Task 05.0). `link_id` and
     `slug` are omitted as redundant with the route scope. `referrer` and
     `user_agent` (and `domain`) are **attacker-controlled strings**: they are
     length-capped and control-stripped by `ClickEventSanitizer` upstream,
     `referrer` additionally has credentials/query/fragment stripped, and every
     cell is JSON-escaped; the frontend renders them as **text only** (subtask 03).
7. **`suspicious_pct`** = `suspicious_events / total_events` against whatever
   `tracking_event.risk_level` data is present; reads `0` pre-06.0. Never
   hardcode. Any "unique visitors"-style figure is a server-computed **count**,
   never a surfaced identifier set.
8. **Authorization** is `Permission::read` on every descriptor, enforced by the
   registry (`AccessGuard::requireRead`), not by the adapter.

## Constraints

- Reuse task 02.0's pagination and the shared time-range parsing for every
  endpoint; no bespoke pagination or bucket enum.
- The hot-path `IClickEventRepository` is **not** modified and gains no new
  methods (ADR 0004 §12); `analytics.link_events` uses the existing `ListEvents`
  with its already-present exact `slug` filter. The new batch/referrer/visitor
  reads live on `IAdminAnalyticsRepository`.
- The seven new identity/audit tables are **not** added to the `db.*` allowlist
  (ADR 0004 §12); only `click_events` is reachable via `db.rows`, and the admin
  events **route** no longer uses `db.rows` at all.

## Tests / success criteria

- [ ] `GET /analytics/links` returns the documented columns, paginated and
      filterable, with distinct counts sourced from a single batch call (no N+1),
      reading `0` on an empty identity table and correct once populated.
- [ ] `analytics.link`, `.link_timeseries`, `.link_referrers`, `.link_visitors`
      return correct data for a seeded link; `bucket` rejects `minute` with
      `invalid_request` and honors the 366-day cap.
- [ ] `analytics.link_events` for slug `ab` returns only `ab`'s events (seed `ab`
      and `abc`, and a link whose domain contains `ab`; assert zero cross-match),
      newest-first, and the body **omits `client_id_hash`** for every role (a test
      pins the exact field set).
- [ ] `suspicious_pct` computes correctly against zero and non-zero risk data;
      `read` is enforced on every descriptor.
