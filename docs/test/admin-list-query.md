# Manual test checklist - Admin list / query surface

Covers `GET /admin/api/v1/url-pairs` (`link.list`) and the shared query
primitives (`PageRequest`, `AdminFilter`, `TimeRange`, `AdminQueryTranslator`,
`PageResponse`) introduced in Milestone 0002 Task 02.0 (ADR 0004 §6/§7, plan C3
wire format). Automated coverage lives in `tests/unit/admin/10`-`16` and
`tests/integration/admin/04`-`08`; this checklist is for exploratory /
human-in-the-loop verification against a running binary.

## Environment / fixtures

1. Build: `cmake --build cmake-build` (never reconfigure the build dir).
2. Create a first admin in a fresh, owner-only data dir:
   `printf '%s\n' "$PW" | cmake-build/url_shortener admin-create-first-admin
   --username admin --password-stdin --admin-data-dir "$DATA"` (password on
   stdin only - never argv, never logged).
3. Start the server with the admin listener on loopback:
   `cmake-build/url_shortener --http-port 8080 --admin-enabled true
   --admin-port 9000 --admin-data-dir "$DATA"`. Do **not** run the binary with
   the repo root as its working directory.
4. Log in and keep the cookie jar + `csrf_token`:
   `curl -sc jar -H 'Content-Type: application/json'
   --data-binary '{"username":"admin","password":"'"$PW"'"}'
   http://127.0.0.1:9000/admin/api/v1/auth/login`.
5. Seed a few links through the public API:
   `curl -s -H 'Content-Type: application/json'
   --data-binary '{"target_url":"https://example.com/a","slug":"man-a"}'
   http://127.0.0.1:8080/api/v1/links` (repeat for `man-b`, `man-c`).

All URLs below use `BASE=http://127.0.0.1:9000/admin/api/v1`.

## Steps

| # | Request | Expected |
|---|---------|----------|
| 1 | `GET $BASE/url-pairs?q=man-` (cookie) | `200`; body is exactly `{"items":[...],"total":3,"page":1,"page_size":50}` (keys in that order); `man-a/b/c` present. |
| 2 | `GET $BASE/url-pairs?page_size=10000&q=man-` | `200`; `"page_size":500` (capped, not rejected). |
| 3 | `GET $BASE/url-pairs?page_size=0` | `400`; body `{"error":{"code":"invalid_request",...,"request_id":...}}`. |
| 4 | `GET $BASE/url-pairs?page=-1` / `?page=+1` / `?page=%201` | `400 invalid_request` for each (sign/whitespace rejected). |
| 5 | `GET $BASE/url-pairs?sort_by=slug&sort_direction=ASC` | `400 invalid_request` (`asc`/`desc` are case-sensitive). |
| 6 | `GET $BASE/url-pairs?sort_by=notafield&sort_direction=asc` | `400 invalid_request` (not in the allowlist). |
| 7 | `GET "$BASE/url-pairs?q=%0A"` | `400` (decoded newline is a control byte). |
| 8 | `GET "$BASE/url-pairs?q=%250A"` | `200` (decoded exactly once to the literal `%0A`). |
| 9 | `GET "$BASE/url-pairs?q=%G1"` / `?q=%2` / `?q=%` | `400` (malformed escape). |
| 10 | `GET "$BASE/url-pairs?q=a%00b"` | `400` (embedded NUL rejected). |
| 11 | 33 distinct query params | `400` (too many query parameters). |
| 12 | `GET $BASE/url-pairs?q=man-&page=100&page_size=2` | `200`; `"items":[]`; `"total":3` (stable, page beyond the end). |
| 13 | `GET $BASE/url-pairs?q=man-&status=all` as an Admin | `200`; includes disabled links. |
| 14 | Same `status=all` as a **read-only** session | `403 not_authorized` (status=all/deleted raise to `write`). |
| 15 | Any response above | carries `X-Content-Type-Options: nosniff`, `Referrer-Policy: no-referrer`, `X-Frame-Options: DENY`, `Cache-Control: no-store`, and an `X-Request-Id` header. |
| 16 | `GET $BASE/url-pairs` with no cookie | `401 not_authenticated` (never a 404 oracle). |
| 17 | `GET $BASE/url-pairs` with `Host: evil.example:9000` | `401 not_authenticated` (DNS-rebinding defence). |
| 18 | `GET http://127.0.0.1:8080/admin/api/v1/url-pairs` (PUBLIC port) | not `200` - the public listener never serves the admin surface. |
| 19 | `q=' OR '1'='1` / `tag=...;DROP TABLE links;--` (SQLite backend) | `200` with zero rows; the `links` table is intact afterwards (re-list returns every seed row). |

## Escalation

- A `500 internal_error` on a well-formed list request is a handler defect
  (`AdminQueryTranslator::fromListResult` could not parse the command result) -
  escalate to `cpp-expert` with the request and `request_id`.
- Any admin content served on the **public** port (step 18 returning `200` or
  leaking `csrf_token`/`permissions`) is an isolation regression - escalate to
  `security-auditor` immediately.
