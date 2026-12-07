# Manual test checklist - URL-pair management & per-link analytics (Task 04.0)

Scope: the admin console URL-pair detail/update/disable adapter and the six
`analytics.link*` read routes. Covers ADR 0004 §3/§6/§7/§8/§11 and threat-model
findings T-157..T-163. Backend only; the frontend checklist lives with `web/admin`.

## Environment / fixtures

1. Build the binary: `cmake --build cmake-build` (never reconfigure the dir).
2. Create a first admin in a fresh, owner-only data dir:
   `printf '%s\n' "<pw>" | cmake-build/url_shortener admin-create-first-admin \
   --username qa-admin --password-stdin --admin-data-dir <dir>`
   (use a runtime-random password; nothing secret is committed).
3. Start the server with both listeners on loopback free ports:
   `cmake-build/url_shortener --http-port <PUB> --http-bind-address 127.0.0.1 \
   --admin-enabled true --admin-port <ADMIN> --admin-data-dir <dir>`.
   Never run the binary with the repo root as its working directory.
4. Log in: `POST http://127.0.0.1:<ADMIN>/admin/api/v1/auth/login` with
   `{"username":"qa-admin","password":"<pw>"}`; keep the `admin_session` cookie
   and the `csrf_token` from the body.

## URL-pair detail & mutation

| # | Step | Expected |
|---|------|----------|
| 1 | `GET /admin/api/v1/url-pairs/<slug>` for a created slug | `200`, body has `"slug":"<slug>"` and a derived `status` |
| 2 | `GET /admin/api/v1/url-pairs/<missing>` | `404 not_found` |
| 3 | `PATCH .../url-pairs/<slug>` `{"enabled":false}` without `X-CSRF-Token` | `403 csrf_failed`; link stays active |
| 4 | Same PATCH with a valid `X-CSRF-Token` | `200`, body `"status":"disabled"` |
| 5 | `PATCH` with a read-only (`User`) session | `403 not_authorized`; stored view unchanged |
| 6 | `PATCH` with `Content-Type: text/plain` or none | `415 unsupported_media_type` |
| 7 | `PATCH` with `Content-Type: application/json; charset=utf-8` | accepted (`200`) |
| 8 | `PATCH` with an `Origin` header not on the admin allowlist | `401 not_authenticated` |
| 9 | `PATCH` after `POST .../auth/logout` (session revoked) | `401 not_authenticated` |
| 10 | `PATCH {"target_url":"https://evil"}` (immutable) | `400 invalid_request`; target unchanged |
| 11 | `PATCH {"enabled":"false"}` / `{"enabled":1}` / `{"enabled":null}` | `400 invalid_request` (type confusion) |
| 12 | `PATCH {"tags":[...21 tags]}`, a 33-char tag, an illegal-char tag | `400 invalid_request` |
| 13 | `PATCH {"metadata":{...51 entries}}`, a 65-char key, a 513-char value | `400 invalid_request` |
| 14 | `PATCH {"campaign":{"name":"<129 chars>"}}` | `400 invalid_request` |
| 15 | `PATCH` with a body > 16 KiB, a > depth-cap nested body, a top-level array, duplicate keys | `400 invalid_request`; no mutation |
| 16 | `PATCH {"expires_at":"2000-01-01T00:00:00Z"}` | `200` accepted (link now expired) |
| 17 | `PATCH {"expires_at":null}` | `200` clears the expiry |
| 18 | `PATCH {"expires_at":"not-a-date"}` | `400 invalid_request` |
| 19 | `PATCH {"enabled":false}` twice (idempotent disable) | both `200 disabled`; one `admin_audit_log` row each |
| 20 | `PATCH` a soft-deleted link | `404 not_found` (pinned behaviour) |
| 21 | Many rapid PATCHes past `--admin-mutation-rate-limit` | `429 rate_limited` with `Retry-After` (<= window); no command |

## Disable -> public redirect (T-161)

| # | Step | Expected |
|---|------|----------|
| 1 | `GET http://127.0.0.1:<PUB>/<slug>` while enabled | `301`/`302` |
| 2 | Disable via the admin PATCH, re-request on `<PUB>` | not a redirect (`410`) within the asserted bound |
| 3 | Re-enable, re-request on `<PUB>` | `301`/`302` again |

Note: with a Redis cache that is unreachable, fail-open invalidation means a
stale (still-enabled) entry can keep serving until its TTL. The in-memory
backend (cache == store) is immediate.

## Per-link analytics (six routes)

| # | Step | Expected |
|---|------|----------|
| 1 | `GET .../analytics/links` | `200`; `items`, `tracking{available:false}`; no `client_id_hash` |
| 2 | `GET .../analytics/links/<slug>` | `200`; `slug`, `status`, `suspicious_pct` |
| 3 | `GET .../analytics/links/<slug>/timeseries?bucket=hour` | `200`; `buckets` |
| 4 | `GET .../analytics/links/<slug>/referrers` | `200`; real referrer rows for THIS slug only; `truncated` flag; no hash |
| 5 | `GET .../analytics/links/<slug>/visitors` | `200`; `items:[]`, `tracking{available:false}` |
| 6 | `GET .../analytics/links/<slug>/events` | `200`; `event_id,occurred_at,status_code,domain,referrer,user_agent`; NO `client_id_hash` |
| 7 | Events for slug `ab` with another link `abc` and a link whose domain contains `ab` | only `ab`'s events (exact-slug scope, T-158) |
| 8 | `?status_code=` 99 / 600 / `abc` | `400`; 100 / 599 | `200` |
| 9 | A 367-day span on detail/timeseries/referrers/events | `400 invalid_request` |
| 10 | An undeclared param (`bucket` on events, `sort_by` on events, `page` on timeseries) | `400 invalid_request` |
| 11 | A hostile slug (`..`, `a%2Fb`, `a%00b`, 65-byte, 2-byte) on any route | `400 invalid_request`, no command |
| 12 | An unknown but valid slug on any route | `404 not_found` |
| 13 | Any GET while anonymous (no cookie) | `401 not_authenticated` |
| 14 | A wrong method (e.g. `POST`) on any admin route | `405` with an `Allow` header |
| 15 | Every success and error response | carries `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, `Cache-Control: no-store` |
| 16 | Any admin route requested on the PUBLIC `<PUB>` port | not `200` (admin surface absent on the public listener) |

## Audit (T-163)

| # | Step | Expected |
|---|------|----------|
| 1 | Any successful/denied/not-found/validation-failed mutation | exactly one `admin_audit_log` row (actor/action/target/result/request-id/hashed-source) |
| 2 | Seed a distinctive marker in `tags`/`metadata`/`campaign`, then inspect the row | the marker appears in NO column (incl. `metadata_json`) |
| 3 | Point the audit repository at a failing backend, disable a link | mutation still `200`; `PersistentAuditSink::failure_count()` increments |
| 4 | Any read (GET) route | writes NO `admin_audit_log` row |
