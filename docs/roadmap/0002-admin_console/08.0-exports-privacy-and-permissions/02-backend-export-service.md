# 02 - Backend Export Service

> Amended 2026-12-05 per the Task 08.0 threat model (T-219..T-233) and rulings
> D1-D5 (status.md, 2026-12-05). Closes spec gaps G1-G9. Exports deliver
> **inline only** over the admin transport (D1); `export.events` allows a
> slug-less dump under a row + range cap and never emits a per-visitor key (D2);
> export-result retrieval re-checks the creating permission and owner (D3);
> completion/failure/retrieval each write a values-free audit row (D4);
> `system.info` gains an allowlisted non-secret privacy field set (D5).

**Parent task:** 08.0 Exports, Privacy, and Permissions
**State:** ✅ Complete
**Depends on:** 01 (`MaskingService`), task 01.0 (admin runtime + `PersistentAuditSink`),
task 03.0/04.0 (analytics reads), task 02.0 (adapter)
**Blocks:** 03

## Objective

Implement data export as **job commands** (ADR 0004 §6), reusing the shipped
`JobRunner`, `commands::IAuditSink`, and `link.export`, plus the export-policy
raise that gates raw-event export to Admin. There is no `ExportController`, no
`ExportService`/`ExportDto` controller stack, and no `UrlPairsAdminRepository`.
Also extends `system.info` with a non-secret privacy field set and wires the
read-only Settings route.

## Files to add / modify

```text
include/url_shortener/admin/service/export_policy.hpp       # add: permission_for raise + pinned caps
src/admin/service/export_policy.cpp                         # add
include/url_shortener/admin/service/export_formatter.hpp    # add: CSV/JSON serializers with formula-injection neutralisation
src/admin/service/export_formatter.cpp                      # add
include/url_shortener/admin/commands/export_commands.hpp    # add: export.analytics / export.events descriptors + job factories
src/admin/commands/export_commands.cpp                      # add
include/url_shortener/admin/http/export_job_registry.hpp    # add: admin-transport job-ownership side table (D3)
src/admin/http/export_job_registry.cpp                      # add
src/admin/commands/admin_command_registration.cpp           # modify: register export.* under the admin bundle only (G8)
src/admin/http/admin_command_endpoints.cpp                  # modify: POST /exports/*, GET /exports/{id}, GET /settings (G3/G9)
include/url_shortener/app/system_info.hpp                   # modify: non-secret PrivacySettings sub-struct (G1/D5)
src/app/system_info.cpp                                     # modify: serialize the allowlisted privacy fields
```

Every new `.cpp` is appended to the matching `ADMIN_*`/source list in
`sources.cmake`. `link.export`, `job.get`/`job.list`/`job.cancel`, and
`system.info` are reused from Milestone 0006 (`system.info` gains an allowlisted
field set only).

## Pinned limits

All values reuse or are derived from shipped constants; one-line justification
each. (Constants: `kMaxInlineExportBytes` = 1 MiB in
`pair_file_access.hpp`; `kExportPageSize` = 200 in `pair_commands.hpp`;
`k_admin_max_range_seconds` = 366 d in `admin/query/time_range.hpp`; `JobRunner`
defaults `worker_count=2`, `queue_capacity=16`, `max_retained_jobs=256` in
`job_runner.hpp`; `--admin-mutation-rate-limit` = 30 / 60 s.)

| Limit | Value | Justification |
|---|---|---|
| Export time-range cap (`from`..`to`) | 366 days (`k_admin_max_range_seconds`) | Reuses the admin `TimeRange`/`AggregateQueryValidator` cap every analytics read already enforces; a slug-less `export.events` is bounded by the same window. |
| `export.events` row cap | 50 000 rows | Bounds the unindexed scan of the never-trimmed in-memory `click_events` store (T-224) independent of row width; over it the job fails with no partial body. |
| `export.analytics` row cap | 10 000 aggregate rows | 366 d × 24 hourly buckets = 8 784; 10 000 covers the maximum hourly span plus filter headroom. |
| `link.export` row cap | as 0006 (paged at `kExportPageSize` = 200, bounded by the inline cap) | Reused unchanged; url-pair metadata only, no identity PII. |
| Inline result size cap (every export kind) | 1 MiB (`kMaxInlineExportBytes`) | Reuses the shipped inline-export cap; the hard stop — over it the job fails `invalid_request` "result too large; narrow the range/filter" with no partial body (T-233, standing req 15). |
| Concurrent-job rule | single process-wide `JobRunner` (`worker_count=2`, `queue_capacity=16`); a submit past the queue returns `busy`, no record created | No new concurrency; relies on the shipped bounded-queue + `busy` guard; all jobs (import/export) serialize process-wide (T-232, standing req 14). |
| Job result retention in memory | `max_retained_jobs` = 256, oldest-first eviction; each `result_json` ≤ 1 MiB; no time-based expiry (in-memory only) | Reuses the shipped `JobStore` retention bound; retained export bodies are in scope for the D3 authorization check (T-230, standing req 12). |
| Per-session export-route budget | the **mutation** budget `--admin-mutation-rate-limit` (default 30 / 60 s), keyed on the session id | Exports are POST mutations and must not share the generous read budget; a burst of export POSTs hits `429 rate_limited` (G9/T-232, standing req 14). |

## Command catalog (ADR 0004 §6)

| Command | Perm | Kind | Args (ArgSpec) | Result |
|---|---|---|---|---|
| `export.analytics` | `read` | job | `format`(`csv`\|`json`),`from`,`to`,`bucket?`(`hour`\|`day`\|`week`), analytics filters | job -> `{rows, data}` (aggregate rows, inline) |
| `export.events` | `read` ->`write` | job | `format`(`csv`\|`json`),`slug?`,`from`,`to`,`status_code?` | job -> `{rows, data}` (masked redirect-event rows, inline) |
| `link.export` | (as 0006) | job | (as 0006) | URL-pair export (reused, no change) |

`export.events` is a `read` base command whose `permission_for` hook raises the
required permission to `write` (ADR 0004 §5, §11), so only `ControlSet::Admin`
can run raw-event export; `export.analytics` stays `read` (available to
read-only). `ExportPolicy` implements that raise and the pinned caps and is
consulted by the job factory, not a controller. All three are jobs: they enqueue
on the one process-wide `JobRunner` and return a `j-`-prefixed job id. There is
**no `path` argument accepted over the admin transport**: the admin runtime does
not carry the `allow_paths` capability, so the job result always carries inline
`data`, never a `path` (G4/D1, standing req 7).

## Export formats

Both export kinds support `csv` and `json`.

- **CSV** (RFC-4180 subset): a fixed header row then one row per record. A field
  is double-quoted when it contains a comma, double quote, CR or LF, with every
  embedded `"` doubled (the shipped `format_csv_row` rule). **On top of that**,
  every untrusted text column (`referrer`, `user_agent`, `domain`, and any
  tag/metadata/campaign/slug column) is neutralised against spreadsheet formula
  injection: if the field's first character is `=`, `+`, `-`, `@`, TAB (0x09) or
  CR (0x0D), a single leading apostrophe `'` is prepended before quoting
  (G6/T-223, standing req 5). Control bytes are already stripped at ingest for
  `referrer`/`user_agent`/`domain`; the serializer never emits a raw
  fingerprint/provider blob (none is stored). The shipped `pair_formatter`
  `format_csv_row` is **not** reused for the new columns (its no-neutralisation
  rationale holds only for `full_url,slug`); `export_formatter` is the new
  serializer.
- **JSON**: a single JSON array of objects, one object per record, each key an
  allowlisted column name, string values escaped with the sanctioned
  `jsonString` helper. A masked-out field is **absent** from the object, never
  `null` (C5, standing req 17).

### Export column sets per role

Masking is uniform, so the columns do not vary by role; the role difference is
only **which kinds a role may run** (read-only cannot run `export.events`).

| Export | Columns (CSV header / JSON keys) | Who may run |
|---|---|---|
| `export.analytics` | `bucket_start, redirects, successful_redirects, failed_redirects, suspicious` (same serializer as `analytics.overview` series; counts only, no identity PII) | Admin + read-only (`read`) |
| `export.events` | `event_id, occurred_at, status_code, domain, referrer, user_agent` — plus `slug` when the export is slug-less (to label each row's link). **No `client_id_hash`, no `*_hash`, no full IP, no per-visitor key** for any role (`MaskingService::clickEventColumns`, D2/T-220, standing req 2). `referrer` is origin-only (`ClickEventSanitizer::ReduceReferrer`). | Admin only (`permission_for -> write`) |
| `link.export` | CSV `full_url, slug`; JSON NDJSON `link.create` args (as 0006) | Admin + read-only (`read`) |

## REST mapping (ADR 0004 §7)

| Admin route | Method | Body | Command | Success | Errors |
|---|---|---|---|---|---|
| `/admin/api/v1/exports/analytics` | `POST` | `{format,from,to,bucket?,filters}` | `export.analytics` | `202 {id,state}` (job id) | `invalid_request` 400, `rate_limited` 429, `busy` 503, `csrf_failed` 403, `unsupported_media_type` 415 |
| `/admin/api/v1/exports/url-pairs` | `POST` | `link.export` body (as 0006) | `link.export` | `202 {id,state}` | as above |
| `/admin/api/v1/exports/redirect-events` | `POST` | `{format,slug?,from,to,status_code?}` | `export.events` | `202 {id,state}` | `not_authorized` 403 (read-only), + as above |
| `/admin/api/v1/exports/{id}` | `GET` | - | `job.get {id}` (via the D3 re-check) | `200` job record (incl. `result.data`) | `not_found` 404, `not_authorized` 403 (D3) |
| `/admin/api/v1/settings` | `GET` | - | `system.info` | `200` allowlisted fields | - |

The three `POST /exports/*` routes are a **new declarative job route kind**
(`AdminJobRoute`, registered like the existing list/object/mutation kinds): they
require a valid session + CSRF + `Content-Type: application/json` (task 01.0
middleware), count against the **mutation** rate budget (G9), parse the
size-capped body with the sanctioned scanner, forward body members verbatim as
command args (the command's `ArgSpec` rejects unknowns), submit the job, and
render the `202 {id,state}` envelope. They forbid a `path` argument (G4). A job
response from these routes is rendered as the accepted-job envelope — the
existing list/object/mutation route kinds that `return internal` on a job
response are unchanged.

`GET /exports/{id}` is **not** the generic `job.get` adapter: it is a bespoke
route that performs the D3 ownership/permission re-check (below) before returning
the record body. Status polling for an export uses this route, not the public
`job.get`.

## D3 — export-result authorization (closes G3/T-219)

`JobRecord` (`commands/job_types.hpp`) carries no owner or required-permission
field, and changing it would alter the command-layer contract shared by every
transport (cli/stdio/tui/public REST). To avoid that cross-transport change, the
re-check is **confined to the admin transport**: a new
`admin::ExportJobRegistry` (a small in-process map owned by
`AdminCommandEndpoints`, bounded to `max_retained_jobs` entries, evicted in step
with the runner) records, at submit time on a `POST /exports/*` route, for each
returned `j-` id: `{required_permission (read|write), owner_session_id,
owner_principal}`. `GET /admin/api/v1/exports/{id}`:

1. looks the id up in `ExportJobRegistry`; an id the admin transport did not
   create is treated as `not_found` (never a generic `job.get` on it);
2. refuses with `not_authorized` unless the current session's `control_set`
   satisfies the recorded `required_permission` (a read-only session cannot read
   an `export.events` result) **and** the current `owner_session_id` matches (a
   session polls only its own export jobs);
3. only then calls `job.get {id}` and returns the record incl. `result.data`.

This keeps the write gate end-to-end for raw-event exports and makes retained
export bodies (T-230) reachable only by the creating session at the creating
permission.

## Requirements

1. `export.analytics`/`export.events` reuse the task 03.0/04.0 analytics reads
   (`IClickEventRepository::GetAggregateStats`, `IAdminAnalyticsRepository`,
   `click_events`) and `link.export` reuses link metadata — none re-query storage
   with export-specific SQL, and none use a `UrlPairsAdminRepository` (dropped).
2. Every export applies the **same** `MaskingService`/projection (subtask 01) as
   the live API before serialization — no export-only masking path (contract
   C5). `export.events` rows use `MaskingService::clickEventColumns` and omit
   `client_id_hash` and every `*_hash` for all roles; `export.analytics` reuses
   the `analytics.overview` aggregate serializer.
3. Both export commands enforce the pinned 366-day range cap and the per-kind row
   cap, page `click_events` in bounded batches (reuse `kExportPageSize`) with a
   short `busy_timeout`, and never hold a store lock across the whole export, so
   a large export does not starve `click_events` ingest or `admin_auth.db` login
   writes (G5/T-224, standing req 6).
4. The admin runtime does **not** carry `allow_paths`; `POST /exports/*` reject a
   `path` argument and the job result always carries inline `data` ≤ 1 MiB, never
   a server-written file (G4/D1, standing req 7). No `GET` download endpoint is
   added this milestone (standing req 8).
5. `export.analytics`/`export.events` are registered **only** when the admin
   runtime bundle is present (G8/T-227, standing req 9), exactly like `user.*`:
   added in `admin_command_registration.cpp` under the relevant service guard.
   The reused `link.export` stays available on all transports by design (url-pair
   metadata only; no identity PII).
6. **Audit (D4, closes G7/T-228, standing req 10/16).** The submit is audited
   automatically by `PersistentAuditSink` (the job command is mutating/audited),
   argument **names** only. In addition, the `export.*` job body writes, through
   the admin audit sink, a values-free row on **completion** (`action` =
   `<command>.completed`, carrying `rows` and outcome, no values) and on
   **failure** (`<command>.failed`, carrying the error code, no values); the
   `GET /exports/{id}` route writes a values-free **retrieval** row
   (`export.result.read`) on a successful or `not_authorized` read, bounded per
   session per window like the identity read-audit. No arg values, no row
   content, no secrets reach the trail.
7. **Settings (D5, closes G1/T-229, standing req 11).** `system.info` is extended
   with a `privacy` sub-object drawn from `PrivacyPolicy::Config` via the same
   normalize-against-allowlist discipline as the existing backend fields:
   `identity_retention_days` (uint), `audit_retention_days` (uint),
   `coarse_ip_granularity` (string enum label, e.g. `"ipv4_24_ipv6_48"`),
   `fingerprint_provider` (string from `{noop,thumbmark,fingerprint_pro}`),
   `tracking_enabled` (bool), `masking` (fixed string `"coarse"`). It emits
   **none** of: `URL_SHORTENER_ANALYTICS_HASH_SALT`,
   `URL_SHORTENER_FINGERPRINT_PRO_API_KEY`, `URL_SHORTENER_ADMIN_CSRF_KEY`, SOCI
   DSNs, TLS key paths, `--admin-data-dir`, or bind addresses. A secret-scan
   assertion (subtask 04) guards the route. There is **no** `settings.set` and no
   `settings:write` (ADR 0004 §9).

## Constraints

- No `ExportController`/`ExportService`/`ExportDto` controller stack and no
  `UrlPairsAdminRepository`; behaviour is descriptors + `ExportPolicy` +
  `export_formatter` + reused services + the thin adapter.
- Raw-event export (`export.events`) is Admin-only via `permission_for -> write`
  on creation **and** via the D3 re-check on result retrieval; it is refused for
  a read-only session with `not_authorized` on both.
- `export.*` and `link.export` over the admin transport require a valid session +
  CSRF (task 01.0 middleware) and count against the mutation rate budget.
- An over-cap export (row cap or 1 MiB inline cap) fails the job with an explicit
  error and no partial body (T-233).

## Security requirements

This subtask owns these standing requirements (threat model §"Standing
requirements for implementers"):

- **1 [T-219]** retrieval re-checks the creating permission + owner session (D3).
- **2 [T-220]** `export.events` uses the `analytics.link_events` projection and
  omits `client_id_hash`/`*_hash` for all roles; slug-less dump is capped (D2).
- **5 [T-223]** CSV formula-injection neutralisation on every untrusted column.
- **6 [T-224]** range + row caps; bounded batches; no store lock across the
  export.
- **7 [T-225]** admin runtime has no `allow_paths`; inline only, no file written.
- **8 [T-226]** no `GET` download endpoint this milestone.
- **9 [T-227]** `export.analytics`/`export.events` registered admin-runtime-only.
- **10 [T-228]/16 [C7]** submit + completion + failure + retrieval audited,
  argument names only, no values/secrets.
- **11 [T-229]** `system.info` privacy extension is an allowlist; no secret;
  secret-scan assertion.
- **12 [T-230]** retained `result_json` size- and count-capped; in scope for the
  D3 check.
- **14 [T-232]** `POST /exports/*` on the mutation budget; concurrency on the
  bounded queue + `busy`.
- **15 [T-233]** over-cap export returns an explicit error, no partial body.

## Tests / success criteria

Unit/integration tests under `tests/unit/admin/` and `tests/integration/admin/`
(prefix `admin__`); see subtask 04.

- [ ] Aggregate analytics export (`export.analytics`) works for admin and (as a
      `read` command) read-only, csv + json, returning a `j-` id.
- [ ] URL-pair export works for admin via the reused `link.export`.
- [ ] Raw redirect-event export (`export.events`) is Admin-only
      (`permission_for -> write`) and still masked; rows carry no
      `client_id_hash`/`*_hash`.
- [ ] A read-only session cannot retrieve an Admin `export.events` result, and a
      session cannot retrieve another session's export job (D3/T-219).
- [ ] Exported IP/fingerprint/event data is masked identically to the live API.
- [ ] CSV formula-injection neutralisation holds for a formula-leading
      referrer/tag.
- [ ] Submit, completion, failure and retrieval all appear in `admin_audit_log`
      with no argument values.
- [ ] A max-range `export.events` runs in bounded batches while an admin login +
      its audit row succeed concurrently.
- [ ] An over-cap export returns an explicit error with no partial body.
- [ ] `export.analytics`/`export.events` resolve `command.not_found` on
      `cmd`/`serve-stdio`/`tui`/public REST.
- [ ] `GET /admin/api/v1/settings` returns only `system.info`'s allowlisted
      fields (incl. the new privacy sub-object); no named secret is present.
</content>
