# Manual test checklist - Admin session login (Milestone 0002 Task 01.0)

Backend-only manual checks for the loopback admin listener, cookie session, and
CSRF flow (ADR 0004 §1-§4; threat model R2/R6/R11/R13/C4). Frontend/browser
steps are covered separately under `web/admin/`.

## Environment / fixtures

- A built `url_shortener` binary (`cmake-build/url_shortener`).
- `curl` and a shell.
- A fresh, empty, owner-only data dir: `DIR=$(mktemp -d); chmod 700 "$DIR"`.
- A non-default analytics hash salt exported in the environment (the admin
  `source_ip_hash` uses it): set `URL_SHORTENER_ANALYTICS_HASH_SALT` to any
  runtime value before starting the server.
- Ports: public `8000` (default), admin `9000` (default, loopback only).

## Steps

1. **First admin bootstrap.** Run
   `printf 'pw-local-123\n' | url_shortener admin-create-first-admin --username op --password-stdin --admin-data-dir "$DIR"`.
   Expected: exit 0; the password and the derived hash never appear in stdout or
   stderr. Re-running it a second time exits non-zero (an active admin exists).
2. **Start the server** with `--admin-enabled --admin-port 9000 --admin-data-dir "$DIR"`
   and the salt env set. Expected: the log line `admin_listener_started` names the
   bind address/port and never the CSRF key; `127.0.0.1:9000` is listening and
   `0.0.0.0:8000` is the public listener.
3. **Login.** `POST http://127.0.0.1:9000/admin/api/v1/auth/login` with
   `Content-Type: application/json` and `{"username":"op","password":"pw-local-123"}`.
   Expected: `200`; `Set-Cookie: admin_session=...; HttpOnly; SameSite=Strict; Path=/admin`
   (no `Secure` on plain HTTP); body `{username, role:"admin", permissions[], csrf_token}`;
   the raw session token is **not** in the body.
4. **auth/me.** `GET .../auth/me` with the cookie. Expected: `200`; the exact
   `permissions[]` for the role; `csrf_token` present; security headers present
   (`X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`,
   `Referrer-Policy: no-referrer`, `Cache-Control: no-store`).
5. **Logout without CSRF.** `POST .../auth/logout` with the cookie but no
   `X-CSRF-Token`. Expected: `403`; body `{error:{code:"csrf_failed", message, request_id}}`
   and an `X-Request-Id` response header.
6. **Logout with CSRF.** Repeat with `X-CSRF-Token: <csrf_token>`. Expected: `204`
   and `Set-Cookie: admin_session=...; Max-Age=0` (cookie cleared).
7. **Post-logout.** `GET .../auth/me` with the old cookie. Expected: `401`
   `not_authenticated` (the session is revoked).
8. **Disabled user (R2).** Log a second user in, disable them through the admin
   user-management path (or the auth store), then repeat `auth/me` on their live
   cookie. Expected: `401` on the next request.
9. **DNS rebinding (R13/T-132).** Repeat `auth/me` with `Host: evil.example:9000`.
   Expected: refused before auth (`401`), not served.
10. **Public isolation (R13).** On the public port: `GET http://127.0.0.1:8000/admin`
    and `GET http://127.0.0.1:8000/admin/api/v1/auth/me`. Expected: neither returns
    `200`; no `csrf_token`/`permissions`/admin identity in either body.

## Cleanup

Stop the server; `rm -rf "$DIR"`.

## Human-escalation paths

- A product defect (wrong status, leaked token, missing header, or an admin
  route answering on the public port) is escalated to `cpp-expert` with the
  failing `file:line`; do not relax the assertion.
