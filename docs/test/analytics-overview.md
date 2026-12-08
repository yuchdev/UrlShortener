# Manual test checklist - Admin analytics overview

Covers `GET /admin/api/v1/analytics/overview` -> `analytics.overview`
(ADR 0004 §6/§7/§12, Milestone 0002 Task 03.0). Automated coverage lives in
`tests/unit/admin/{20,21}_*`, `tests/unit/admin/22_admin_list_route_registration_test.cpp`,
`tests/integration/admin/{11,12,13,14}_*`, `tests/contract/admin/02_*`, and the
e2e section `tests/e2e/scripts/sections/33_admin_analytics_overview.sh`. This
checklist is the human-exploratory pass for a real deployment.

## Environment / fixtures

- A built `cmake-build/url_shortener`.
- A fresh, owner-only admin data dir and a first admin created via
  `url_shortener admin-create-first-admin --username <u> --password-stdin`.
- Start with `--admin-enabled true --admin-port <A> --http-port <P>`; set
  `URL_SHORTENER_ANALYTICS_HASH_SALT` to a runtime-random value.
- A logged-in admin session cookie (`admin_session`) and its `csrf_token`.
- `curl`, `python3`. No secrets are hardcoded; generate them at runtime.

## Steps

| # | Step | Expected result |
|---|------|-----------------|
| 1 | Create a link via public REST, redirect it a few times, then poll the overview with a `from`/`to` window bracketing now and `bucket=hour`. | `200`; `totals.redirects` converges to the redirect count; `successful_redirects + failed_redirects == redirects`; `series.redirects` is zero-filled, ascending, contiguous and sums to `totals.redirects`. |
| 2 | Call the overview with no `from`/`to`. | `200`; `range` is the last 24 h ending "now"; `bucket` defaults to `day`. |
| 3 | Call with `bucket=hour`, `bucket=day`, `bucket=week`. | `200`; series bucket starts are UTC-aligned; a **week bucket starts on Thursday 00:00:00 UTC** (epoch-0 alignment). |
| 4 | Call with `timezone=America/New_York` (otherwise identical params). | `200`; bucket starts are **unchanged** vs. no timezone (bucketing is UTC; `timezone` is validated-only). |
| 5 | Call with a `slug` and/or `link_id` filter. | Totals and series narrow to the matching events. A **non-existent slug yields the zero-state with `200`, never a `404`.** |
| 6 | Create/disable/soft-delete/expire links, re-read the overview. | `totals.active_url_pairs` reflects only currently-active links and is **not** scoped by `from`/`to`. |
| 7 | Inspect `totals`. | The seven identity/risk totals (`unique_visitor_profiles`, `unique_fingerprints`, `unique_ips`, `suspicious_events`, `bot_events`, `tampering_events`, `fingerprint_regeneration_attempts`) are present and `0`; `series.suspicious` is `[]` (until Tasks 05.0/06.0). |
| 8 | Send bad parameters: `from` only, `to` only, `from>to`, non-numeric/negative/overflowing epoch, `bucket=minute`, a malformed `timezone`, a duplicated parameter, and list-only params (`page`, `sort_by`). | Each is `400` with `{"error":{"code":"invalid_request",...}}` in the common envelope. |
| 9 | Call the overview with no cookie, and with a mismatched `Host` header. | Both are `401 not_authenticated` (a refused Host is not a different oracle). |
| 10 | Log in as a read-only (`User`) account and read the overview. | `200`; the body is identical to the admin body for the same query. |
| 11 | Exceed the per-session list/object rate limit (set `--admin-list-rate-limit 1`). | `429 rate_limited` with a `Retry-After` header: a positive integer no larger than the window. |
| 12 | Inspect success and error response headers. | `Cache-Control: no-store`, `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, and a non-empty `X-Request-Id` on both. |
| 13 | Read the admin `audit.list` after a successful overview read. | No new `admin_audit_log` row (a read is not audited). |
| 14 | Request `GET /admin/api/v1/analytics/overview` on the **public** `--http-port`. | Not `200` (the admin route is absent from the public listener); `analytics.overview` is absent from the public `command.list` / generated catalog. |

## Human-escalation paths

- A `500 internal_error` from the overview (non-object command body) -> escalate
  to `cpp-expert`; the object-route adapter treats a non-object `result_json` as
  a handler programming error.
- A torn/ inconsistent response under concurrent redirects (series not summing
  to totals within one body) -> escalate; the live click store read must be a
  single consistent snapshot.
