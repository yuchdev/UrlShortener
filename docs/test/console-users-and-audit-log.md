# Manual test checklist - Console users & audit log (Task 07.0)

Scope: console-user management (`user.*` behind `/admin/api/v1/console-users`),
the audit-log read (`audit.list` behind `GET /admin/api/v1/audit-log`), the two
console pages (`/admin/console-users`, `/admin/audit-log`) and the read-only role
as a real user sees it. Covers ADR 0004 §3/§5-§8 and threat-model findings
T-186..T-203. The automated counterparts are `web/admin/e2e/contract.spec.ts`,
`console-users.spec.ts`, `audit-log.spec.ts` and `readonly-permissions.spec.ts`
(real server, real browser); this list is what a person repeats by hand.

## Environment / fixtures

1. Build the binary: `cmake --build cmake-build` (never reconfigure the dir) and
   the console: `npm run build` in `web/admin`.
2. Create a first admin in a fresh, owner-only data dir:
   `printf '%s\n' "<pw>" | cmake-build/url_shortener admin-create-first-admin \
   --username qa-admin --password-stdin --admin-data-dir <dir>`
   (use a runtime-random password; nothing secret is committed).
3. Start the server on loopback with the console assets:
   `cmake-build/url_shortener --http-enabled false --admin-enabled true \
   --admin-port <ADMIN> --admin-data-dir <dir> --admin-assets-dir web/admin/dist`.
   Never run the binary with the repo root as its working directory.
4. Open `http://127.0.0.1:<ADMIN>/admin/` in a browser and sign in as `qa-admin`
   (browser A). Keep a second browser profile or a private window at hand for the
   users you create (browser B).
5. For the API steps, log in with
   `POST http://127.0.0.1:<ADMIN>/admin/api/v1/auth/login`
   `{"username":"qa-admin","password":"<pw>"}`; keep the `admin_session` cookie and
   the `csrf_token` from the body. Every mutation needs `Content-Type:
   application/json` and `X-CSRF-Token`.
6. Passwords used below are made up on the spot (12 to 1024 bytes). Write none of
   them into a ticket, a screenshot or this file.

## Console users page (browser A, admin)

| # | Step | Expected |
|---|------|----------|
| 1 | Open **Console Users** from the navigation | Table `Username, Role, Created At, Last Login, Status, Actions`; `qa-admin` is marked **You**, `Admin`, `Active` |
| 2 | With `qa-admin` as the only active admin, look at its row | "The only active admin cannot be disabled or demoted."; its **Disable** and **Make Read-only** do nothing when pressed |
| 3 | **Create user**: look at the dialog before typing | Role preselected **Read-only**; both password fields masked; no "generate" or "copy" control |
| 4 | Type username `Ab`, then `disable`, then a valid name with an 11-character password, then two different passwords | Each is refused next to its field (`Not a valid username…`, `"disable" is reserved…`, `Too short: 11 bytes…`, `The two entries are not the same.`); the browser's network panel shows no request |
| 5 | Create `qa-reader` (Read-only) with a valid password | "User qa-reader created."; row `Read-only`, `Active`, no last login; one `POST …/console-users` with exactly `username`, `password`, `role` in its body |
| 6 | Right after step 5, search the page source, the address bar and the console for the password | Not found anywhere; the dialog is closed, and reopened it is empty |
| 7 | Create `qa-reader` again | "Username not available … Usernames cannot be reused"; the username stays in the field, both password fields are empty |
| 8 | In browser B sign in as `qa-reader` | Dashboard; badge **Read-only** |
| 9 | Browser A: **Disable** `qa-reader`, read the confirmation, confirm | Dialog names `qa-reader`; then "User qa-reader disabled.", row `Disabled`, the action becomes **Enable** |
| 10 | Browser B: click any navigation item | Thrown back to the login page; signing in with the correct password shows "Invalid username or password." |
| 11 | Browser A: **Enable** `qa-reader` | "User qa-reader enabled."; browser B is still signed out, and can now sign in again |
| 12 | Browser A: **Make Admin** on `qa-reader`, confirm | Dialog names the user and the new role; "qa-reader is now Admin."; browser B is signed out by its next click and, signed in again, sees **Console Users** and **Audit Log** |
| 13 | Browser A: **Make Read-only** on `qa-reader` | "qa-reader is now Read-only."; browser B is signed out again |
| 14 | Browser A: **Reset password** of `qa-reader` with a new password | "Password of qa-reader reset."; browser B is signed out; the old password is refused, the new one works; browser A is still signed in |
| 15 | Create a second admin `qa-admin2`, sign in as it in browser B, and reset **its own** password there | The dialog warns "This is your own account: this will sign you out."; browser B lands on the login page with "Your password was changed. Sign in again with the new password." |
| 16 | Browser B (`qa-admin2`): **Disable** its own account | Warning about signing out; login page with "Your account was disabled, so you have been signed out."; `qa-admin` is again the only active admin |
| 17 | Double-click a confirm button quickly (any dialog) | One request only |
| 18 | Reload the page during any step | Signed in as before; no state is kept in web storage (DevTools > Application: local and session storage are empty) |

## Console-user API

| # | Step | Expected |
|---|------|----------|
| 1 | `GET /admin/api/v1/console-users` | `200`; `{items,total,page,page_size}`; each item has exactly `username, role, status, created_at` and, once the user signed in, `last_login_at` - no hash, no id |
| 2 | `GET …/console-users?sort_by=username&sort_direction=desc` | `200`, names descending |
| 3 | `?sort_by=username` alone, `?sort_by=role&sort_direction=asc`, `?status=active` | `400 invalid_request` each |
| 4 | `POST …/console-users` `{"username":"qa-api","password":"<12+ bytes>","role":"read-only"}` | `200` with the summary |
| 5 | The same again; with `QA-API`; after disabling `qa-api` | `409 slug_conflict` "username already exists" each time |
| 6 | Usernames `ab`, `has space`, `.dot`, `enable`, `disable`, `reset-password`, 65 characters | `400 invalid_request`; the message is `username` (or `username: too_long`) and never the value |
| 7 | Password of 11 bytes / 1025 bytes; of exactly 12 / 1024 bytes | `400` `password` / `password: too_long`; `200` for both ends |
| 8 | Role `superuser` or `user`; no role; an extra member `"is_admin":true` | `400` `role: not_in_enum` / `role: missing` / `is_admin: unknown` |
| 9 | Any mutation without `X-CSRF-Token`; with `Content-Type: text/plain`; without a cookie | `403 csrf_failed`; `415 unsupported_media_type`; `401 not_authenticated` |
| 9a | After step 9 (first two cases, sent with a valid session): audit log, **Action** = `permission_denied` | Rows with result `csrf_failed` / `unsupported_media_type` that name the session's user (not an empty user). These rows are bounded to one per peer and reason per minute, so repeat the step after a minute's pause if another refusal came first |
| 10 | `PATCH …/console-users/nobody` `{"role":"admin"}`; `POST …/nobody/disable` `{}` | `404 not_found` "user not found" |
| 11 | `POST …/console-users/QA-API/disable`, `…/a%2Fb/disable`, `…/enable/disable` | `400 invalid_request` "invalid username" |
| 12 | `POST …/qa-api/disable` with no body; `PATCH …/qa-api` `{"role":"admin","status":"disabled"}` | `400` "request body must be a JSON object"; `400` `status: unknown` |
| 13 | With `qa-admin` the only active admin: `POST …/qa-admin/disable` `{}` and `PATCH …/qa-admin` `{"role":"read-only"}` | `400 invalid_request` "cannot disable or demote the last active admin"; `qa-admin` unchanged and still signed in |
| 14 | Open two sessions of `qa-api`, then disable it | Both sessions answer `401` on `GET …/auth/me`; login refused; after enable both sessions stay `401`, a new login works |
| 15 | Open two sessions of `qa-api`, then reset its password | Both sessions `401`; old password refused, new one accepted |
| 16 | Open a session of `qa-api`, then change its role | The session answers `401`; a new login reports the new role and permission list |
| 16a | Open a session of `qa-api`, then `PATCH` it to the role it already has | `200` with the unchanged summary; the session still answers `200` (only a real change of role signs the user out) |
| 16b | Create a user whose password holds a double quote, a backslash, a tab and a newline (sent as `\"`, `\\`, `\t`, `\n` in the JSON body), then log in with the same JSON string | `200` on both; the same password with the escapes spelled out literally (`\\t`) is `401` |
| 17 | More than 30 mutations in one session within a minute | `429 rate_limited` with `Retry-After`; nothing is changed by the refused requests |
| 18 | Any of the above on the public port (if the public listener is enabled) | not `200`: the console-user routes do not exist there |

## Audit log page (browser A, admin)

| # | Step | Expected |
|---|------|----------|
| 1 | Open **Audit Log** | Columns `Time, Console User, Transport, Action, Target Type, Target ID, Result, Source, Fields, Request ID`; newest first; no column can be sorted |
| 2 | Look for the rows of the steps above | `login.success` / `login.failure` / `logout` rows (`session`, "Network peer recorded"); `user.create`, `user.disable`, `user.enable`, `user.set_role`, `user.reset_password` rows with result `ok` |
| 3 | Read the **Fields** of a `user.create` and a `user.reset_password` row | The names `password`, `role` / `password` - names only. No password, no hash, no IP address anywhere in the table or in the response (network panel) |
| 4 | Read **Target ID** of the `user.*` rows | A 32-character id, the same for every change of one user; the username of the changed user appears nowhere in the row |
| 5 | Read **Source** | "Network peer recorded" or an em-dash; never an address, never a hash |
| 6 | On the login page (browser B) try to sign in as `<img src=x onerror=alert(1)>` with any password, then **Refresh** the audit log | A `login.failure` row whose name is exactly those characters, marked **Unverified name**; no image, no dialog, no console error |
| 7 | Filter **Action** = `login.failure`; then = `login`; then = `LOGIN.FAILURE` | Only failed sign-ins; then "No matching audit entries" twice (filters match the whole value, case-sensitive) |
| 8 | Add **Console user** and **Result** filters; copy the address into a new tab | The address carries `user`, `action`, `result`; the new tab shows the same rows and the same filter values |
| 9 | Paste more than 128 bytes into a filter | "Too long: … bytes, the limit is 128."; the list and the address do not change; no request |
| 10 | **Clear all filters** | Filters gone from the fields and the address |
| 11 | Set **Rows per page** to 25 with more than 25 rows; use Next / Last / First | "Page n of m" follows; each row appears once; the address carries `page` |
| 12 | Choose a custom time range in the past with no activity | "No audit entries - Nothing was recorded in the selected time range." |
| 13 | Leave the page open for a few minutes while doing other things in browser B | The list does not change by itself; it changes on **Refresh** |
| 14 | In the network panel, inspect every request to `/audit-log` | Only `from`, `to`, `page`, `page_size` and the filters that are set; never `sort_by` |

## Audit-log API

| # | Step | Expected |
|---|------|----------|
| 1 | `GET /admin/api/v1/audit-log` | `200`; `{items,total,page,page_size}`; each item has `occurred_at, console_user, transport, action, result, fields, source_present` and, only when present, `target_type`, `target_id`, `request_id`; never `source_ip_hash` |
| 2 | `?sort_by=occurred_at`, `?sort_by=occurred_at&sort_direction=desc`, `?bucket=day`, `?user=a&user=b` | `400 invalid_request` each |
| 3 | `?from=10&to=5`; `?to=4000000001`; a 367-day span | `400 invalid_request` each; a 366-day span and `?from=0` alone are `200` |
| 4 | `?user=<129 bytes>`; `?action=a%09b` | `400 invalid_request` |
| 5 | `?page_size=1000` | `200` with `page_size` 500 |
| 6 | `POST /admin/api/v1/audit-log` | `405` with `Allow: GET` |
| 7 | Read the log three times in one session, then `?action=audit.read` | One `audit.read` row for that session, not three; `source_present` is `true` (the source itself is stored server-side and never returned) |
| 7a | Do several audited things within one second (e.g. three refused `user.*` calls as a read-only user), then read the log | Newest first also inside that second: the rows appear in the reverse of the order they were written in, and paging does not shuffle them |
| 8 | More than 120 reads in one session within a minute | `429 rate_limited` with `Retry-After` |

## Read-only role (browser B as `qa-reader`)

| # | Step | Expected |
|---|------|----------|
| 1 | Sign in | Dashboard; badge **Read-only**; navigation is exactly Dashboard, Analytics Overview, URL Pairs, Referrers, Settings |
| 2 | Type the addresses `/admin/console-users`, `/admin/audit-log`, `/admin/visitor-profiles`, `/admin/fingerprints`, `/admin/ips` | "Not available - Your role does not include …"; the network panel shows no API request for any of them |
| 3 | Open **URL Pairs** and the link analytics list; open the Status filter | Options: all active, Disabled, Expired - no "All", no "Deleted"; no Disable/Enable/Edit button anywhere |
| 4 | Type `/admin/url-pairs?status=deleted` | The default list is shown, `status` disappears from the address, and no request carries `status=deleted` |
| 5 | Open a link's page | Readable; no edit form, no enable/disable control |
| 6 | API as `qa-reader`: `GET …/auth/me` | role `read-only`, permissions exactly `analytics:read, url_pairs:read, settings:read, exports:create_aggregate` |
| 7 | API as `qa-reader`: `GET …/console-users`; every `POST`/`PATCH` under `/console-users` (with its CSRF token) | `403 not_authorized` "permission denied" each; the user list is unchanged afterwards |
| 8 | API as `qa-reader`: `GET …/audit-log` | `403 not_authorized` |
| 9 | API as `qa-reader`: `PATCH …/url-pairs/<slug>` `{"enabled":false}` | `403 not_authorized`; the link is unchanged |
| 10 | API as `qa-reader`: `GET …/url-pairs?status=all`, `?status=deleted`, and the same on `…/analytics/links` | `403 not_authorized` each; `?status=disabled` is `200` |
| 11 | Browser A (admin): audit log filtered by **Console user** = `qa-reader` | The refusals of steps 7-9 are on record with result `not_authorized` (one `audit.read` row for the refused reads), each with field names only |

## No secret in any sink (T-188)

| # | Step | Expected |
|---|------|----------|
| 1 | Create a user and reset a password with two distinctive made-up passwords | - |
| 2 | Search the server's log output for both | Not found |
| 3 | Search every `GET …/audit-log?page_size=500` page and `GET …/console-users` for both | Not found; no 64-hex value either |
| 4 | Search the files under `<dir>` for both (`grep -r`) | Not found (only salted hashes are stored) |
| 5 | Look at the browser history and the address bar after the dialogs | No password in any URL |

## Cleanup

Stop the server and delete `<dir>`. Close browser B's profile or private window.

## Human-escalation paths

- A password, a hash or an address visible in any response, log line or page:
  stop and report to the security owner; do not paste the value.
- A disabled, demoted or re-keyed user whose old session still answers `200`:
  treat as a broken-access-control defect (T-187), not a test glitch.
- The last active admin disabled or demoted: the console is locked out; recovery
  is the local `admin-create-first-admin` CLI after deactivating rows out of band.
