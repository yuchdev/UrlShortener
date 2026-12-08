# Manual test checklist - Visitor, fingerprint and IP explorer (Tasks 05.0, 06.0)

Scope: the identity explorer - `visitor.*`, `fingerprint.*` and `ip.*` behind
fifteen `GET` routes under `/admin/api/v1/visitor-profiles`, `/fingerprints` and
`/ips`, the six console pages (`/admin/visitor-profiles`, `/admin/fingerprints`,
`/admin/ips` and their `/{id}` pages), the Admin-only rule, the separate identity
rate budget and the read audit. Covers ADR 0004 §6/§7/§11 and threat-model
findings T-167..T-185. The automated counterparts are
`web/admin/e2e/contract.spec.ts` (block "identity explorer"),
`identity-explorer.spec.ts`, `identity-populated.spec.ts` (populated data and
tracking, Task 06.0/05), `readonly-permissions.spec.ts` and
`link-analytics-contract.spec.ts` (real server, real browser), and the Vitest/MSW
page tests under `web/admin/src/pages/`; this list is what a person repeats by
hand.

> **Where the data comes from.** Identity rows are written only by the tracking
> pipeline of Task 06.0, and only on a server started with
> `--fingerprint-tracking-enabled true`. Sections A-F need no data: do them on a
> server without tracking, where every identity list is **empty**, every record is
> `404` and `tracking.available` is `false`. Sections G and H need a server with
> tracking and a few posted events (see "Tracking fixtures"). Do not insert rows
> into `admin_auth.db` by hand: the tables hold keyed digests, and a hand-made row
> is not what the writer produces.

## Environment / fixtures

1. Build the binary: `cmake --build cmake-build` (never reconfigure the dir) and
   the console: `npm run build` in `web/admin`.
2. Create a first admin in a fresh, owner-only data dir:
   `printf '%s\n' "<pw>" | cmake-build/url_shortener admin-create-first-admin \
   --username qa-admin --password-stdin --admin-data-dir <dir>`
   (use a runtime-random password; nothing secret is committed).
3. Start the server on loopback with the console assets:
   `URL_SHORTENER_ANALYTICS_HASH_SALT=<random> cmake-build/url_shortener \
   --http-enabled false --admin-enabled true --admin-port <ADMIN> \
   --admin-data-dir <dir> --admin-assets-dir web/admin/dist`.
   Never run the binary with the repo root as its working directory. The identity
   budget is left at its default: 30 identity reads per session and 60 s
   (`--admin-identity-rate-limit`, `--admin-identity-rate-window-seconds`).
   Sections A-D stay below it if done at a human pace; wait a minute, or sign in
   again, if "Try again in N s" appears before section E.
4. Open `http://127.0.0.1:<ADMIN>/admin/` and sign in as `qa-admin` (browser A).
   In **Console Users** create a read-only user `qa-reader` and sign in as it in a
   second browser profile or private window (browser B).
5. For the API steps, log in with
   `POST http://127.0.0.1:<ADMIN>/admin/api/v1/auth/login`
   `{"username":"…","password":"<pw>"}`; keep the `admin_session` cookie.
6. `<ID>` below is any string of exactly 32 lowercase hex digits, e.g.
   `0123456789abcdef0123456789abcdef`. No record has it.
7. All example networks are documentation ranges (RFC 5737 `192.0.2.0/24`,
   `198.51.100.0/24`, `203.0.113.0/24`; RFC 3849 `2001:db8::/32`). Use nothing
   else in a ticket or a screenshot.

### Tracking fixtures (sections G and H only)

1. Start a second server like step 3, but **with** the public listener and
   tracking: replace `--http-enabled false` by `--http-port <PUBLIC>
   --http-bind-address 127.0.0.1` and add `--fingerprint-tracking-enabled true
   --fingerprint-provider thumbmark`. The log must contain `tracking_enabled`.
   Tracking needs the admin console and a non-default salt; without either the
   server says so at start-up and the tracking routes do not exist.
2. Create two links on the public listener:
   `POST http://127.0.0.1:<PUBLIC>/api/v1/links`
   `{"slug":"qa-calm","target_url":"https://example.com/calm"}`, and the same for
   `qa-risk`.
3. Post events to `POST http://127.0.0.1:<PUBLIC>/api/v1/tracking/fingerprint`
   with `Content-Type: application/json`. Each answers an empty `204`; rows appear
   within about a second. Send them **one after the other**, in this order:
   - three calm visitors on `qa-calm`:
     `{"slug":"qa-calm","provider":"thumbmark","visitor_id":"qa-v1","fingerprint":"qa-f1","browser_family":"ExampleBrowser","confidence":0.9}`,
     then `qa-v2`/`qa-f2` with `"provider":"noop"`, then `qa-v3`/`qa-f3` with
     `"provider":"fingerprint_pro"`; add the header
     `Referer: https://news.example/some/path?x=1` to the third;
   - one visitor with eight fingerprints on `qa-risk`: `"visitor_id":"qa-shift"`
     with `"fingerprint":"qa-s1"` ... `"qa-s8"` (same other members); add
     `"bot":true` to the eighth;
   - one more: `"visitor_id":"qa-bot","fingerprint":"qa-bot","bot":true,"vpn":true,"tampering":true,"tampering_confidence":0.95`
     (same other members).
4. The default budget is 60 tracking posts per peer and 60 s
   (`--fingerprint-tracking-rate-limit`); the fixtures stay far below it. Keep the
   total under 50 events: from the 50th event of one network on, every event also
   scores "high activity".
5. All posts come from `127.0.0.1`, so there is exactly one network,
   `127.0.0.0/24`.

## A. List pages (browser A, admin)

| # | Step | Expected |
|---|------|----------|
| 1 | Sign in and look at the navigation | **Visitor Profiles**, **Fingerprints**, **IP Addresses** are listed between URL Pairs and Referrers |
| 2 | Open the network panel, then move the pointer over the three items and Tab through them | No request to `/visitor-profiles`, `/fingerprints` or `/ips` |
| 3 | Open **Visitor Profiles** | Heading, the note "Administrators only; every read of identity data is recorded in the audit log and rate limited.", and "No visitor profiles to show - No identity data has been collected yet, or none is retained any more. …"; exactly one request, with `page=1&page_size=50&sort_by=last_seen_at&sort_direction=desc` and nothing else |
| 4 | Look for a search field | There is none: only the **Risk level** list (Any, Low, Medium, High, Critical) |
| 5 | Choose **Risk level** = High | The address gains `risk_level=high`; one request with `risk_level=high`; "No matching visitor profiles - Nothing matches the selected filters - or no identity data has been collected yet."; **Clear filters** removes it again |
| 6 | Open **Fingerprints** | The same empty state for fingerprints; filters **Provider** (Any, noop, thumbmark, fingerprint_pro) and **Risk level** |
| 7 | Open **IP Addresses** | "No IP networks to show"; the page speaks of networks, never of addresses |
| 8 | Type `/admin/fingerprints?provider=acme&risk_level=severe&sort_by=id&sort_direction=asc&q=x` | The plain empty list; the request carries only `page`, `page_size`, `sort_by=last_seen_at`, `sort_direction=desc`; no `400` in the network panel |
| 9 | Type `/admin/fingerprints?sort_by=confidence&sort_direction=asc&provider=noop&page=3&page_size=25` | The request carries exactly these six parameters |
| 10 | Press **Refresh** once; leave the page open for two minutes | One request per press; none by itself |
| 11 | DevTools > Application | Local storage and session storage are empty; `document.cookie` is empty (the session cookie is HttpOnly) |

## B. Record pages (browser A, admin)

| # | Step | Expected |
|---|------|----------|
| 1 | Type `/admin/visitor-profiles/not-an-id` | "Invalid visitor profile address - This is not a valid visitor profile address … Nothing was requested."; the network panel shows no API request; the text `not-an-id` is not shown on the page |
| 2 | The same with `<ID>` in upper case, with 31 and 33 digits, with a 64-digit hex string and with `203.0.113.7`, on all three record routes | The same state each time; no request |
| 3 | Type `/admin/visitor-profiles/<ID>` | Heading "Visitor profile 01234567…"; exactly one request, answered `404`; "Visitor profile not found - No visitor profile has this ID. It may no longer be retained."; no retry |
| 4 | The same on `/admin/fingerprints/<ID>` and `/admin/ips/<ID>` | "Fingerprint not found" / "IP network not found"; one request each |
| 5 | Type `/admin/ips/<ID>?open=events,visitors` | Still one request (the record): without a record no related list is asked for |

## C. Identity API (admin session)

| # | Step | Expected |
|---|------|----------|
| 1 | `GET …/visitor-profiles`, `…/fingerprints`, `…/ips` | `200` `{"items":[],"total":0,"page":1,"page_size":50}` - these four members, no `tracking` member; `Cache-Control: no-store` |
| 2 | `GET …/visitor-profiles/<ID>`, `…/fingerprints/<ID>`, `…/ips/<ID>` | `404 not_found` "visitor not found" / "fingerprint not found" / "ip not found" |
| 3 | `GET …/visitor-profiles/<ID>/events`, `/fingerprints`, `/ips`; `…/fingerprints/<ID>/events`, `/ips`, `/regenerations`; `…/ips/<ID>/events`, `/fingerprints`, `/visitors` | `200` with the empty envelope each (a related list of an id nobody has is empty, not `404`) |
| 4 | `GET …/visitor-profiles/<ID>/regenerations`, `…/ips/<ID>/signals`, `…/ips/<ID>/` | `404 not_found` "Route not found" |
| 5 | `?page=3&page_size=7`; `?page_size=1000` | Echoed as sent; `page_size` capped at 500 |
| 6 | `?sort_by=redirect_count&sort_direction=asc` on each list; `?sort_by=confidence&sort_direction=desc` on fingerprints | `200` |
| 7 | `?sort_by=last_seen_at` alone; `?sort_by=id&sort_direction=asc`; `?sort_by=confidence&sort_direction=asc` on visitors or ips; `?sort_by=last_seen_at&sort_direction=up` | `400 invalid_request`: "sort_by and sort_direction must be supplied together" / "invalid sort_by" / "invalid sort_by" / "sort_direction must be asc or desc" |
| 8 | `?risk_level=high`; `?risk_level=HIGH`; `?risk_level=severe` | `200`; `400` "risk_level: not_in_enum" twice |
| 9 | `?q=x`, `?ip=203.0.113.7`, `?ip_hash=…`, `?visitor_hash=…`, `?fingerprint_hash=…`, `?from=1&to=2`; `?provider=noop` on visitors or ips | `400` "unknown query parameter: <name>" each - there is no free-text, hash, address or time filter |
| 10 | `?page=1&page=2`; `?page=0`; `?page_size=abc` | `400` "duplicate query parameter: page" / "page must be an integer >= 1" / "page_size must be an integer >= 1" |
| 11 | Any parameter on a record route (`…/ips/<ID>?page=1`); a filter or a sort on a related route (`…/ips/<ID>/events?risk_level=low`) | `400` "unknown query parameter: …" |
| 12 | `{id}` = `XYZ`, 31 digits, 33 digits, upper case, 64 hex digits, `<ID minus last digit>%2F`, on the record and on each related route | `400 invalid_request` "invalid id" each |
| 13 | `…/visitor-profiles/%30123456789abcdef0123456789abcdef` (the first `0` percent-encoded once) | `404` "visitor not found": the id is decoded once and looked up |
| 14 | `POST`, `PUT`, `PATCH`, `DELETE` (with the JSON content type and the CSRF token) on any of the fifteen routes | `405 method_not_allowed` with `Allow: GET` |
| 15 | Any of the routes without a cookie | `401 not_authenticated` (also for a malformed id) |
| 16 | `GET …/analytics/overview` | `tracking` is `{"available":false}` |
| 17 | Search every body received above for `_hash` and for a run of 64 hex digits | Neither is found |

## D. Read-only role (browser B / API as `qa-reader`)

| # | Step | Expected |
|---|------|----------|
| 1 | Look at the navigation | No Visitor Profiles, Fingerprints or IP Addresses |
| 2 | Type `/admin/visitor-profiles`, `/admin/fingerprints/<ID>`, `/admin/ips?risk_level=high` | "Not available - Your role does not include the identity explorer."; no API request at all |
| 3 | API: each of the fifteen routes, with and without valid parameters | `403 not_authorized` "permission denied" - the same answer whether or not a record could exist |
| 4 | API: `…/visitor-profiles/XYZ`; `…/visitor-profiles?q=x` | `400 invalid_request` (the same answers an admin gets; the grammar and the parameter set are checked before the role) |
| 5 | API: `GET …/analytics/links/<slug>/visitors` | `403 not_authorized`: the visitors of a link are a visitor traversal too. The link's summary, time series, referrers and events stay `200` |
| 6 | API: `GET …/analytics/overview` | `200`; the aggregate counts `unique_visitor_profiles`, `unique_fingerprints`, `unique_ips` are there - that is what the role keeps |

## E. Read audit and rate budget

| # | Step | Expected |
|---|------|----------|
| 1 | As `qa-admin` in a fresh session: `GET …/visitor-profiles?risk_level=critical` three times, then `…/visitor-profiles/<ID>/events` and `…/visitor-profiles/<ID>/ips` | - |
| 2 | Browser A: **Audit Log**, filter **Action** = `visitor.list` | One row for that session (not three): `qa-admin`, `admin`, target type `visitor`, result `ok`, "Network peer recorded", **no** field names, a request id |
| 3 | Filter **Action** = `visitor.related` | One row for the session, with target id `<ID>` |
| 4 | Read the rows and the response in the network panel | No `critical`, no `risk_level`, no page or sort; no `source_ip_hash`, no digest - only `source_present` |
| 5 | Filter **Console user** = `qa-reader` after section D | `visitor.list` / `.get` / `.related`, `fingerprint.*`, `ip.*` rows with result `not_authorized`, target id `<ID>` on the `get` / `related` rows, no field names |
| 6 | Filter **Action** = `visitor.get` and **Result** = `ok` after section B/C | No row: a `404` is not a read. A `400` and a `429` leave no row either |
| 7 | In one session send 30 identity reads within a minute (any mix of the fifteen routes; a `404` and a refused parameter count, a malformed id and a `405` do not), then one more | `429 rate_limited` "too many requests" with `Retry-After` of 1 to 60 seconds, on every identity route |
| 8 | In the same session: `GET …/console-users`, `…/audit-log`, `…/analytics/overview` | `200`: the identity budget is separate from the read budget |
| 9 | Sign in again (a new session) and `GET …/visitor-profiles` | `200`: the budget is per session |
| 10 | Browser A, after step 7 in the browser's own session: open **Visitor Profiles** and press **Refresh** until refused | "This session sent too many requests. Try again in N s."; the page stays as it was; nothing is retried by itself |

## F. Logout and storage (browser A)

| # | Step | Expected |
|---|------|----------|
| 1 | Visit the three lists, then **Log out** | The login page |
| 2 | Press the browser's Back button; type `/admin/visitor-profiles/<ID>` | The login page again; no identity request in the network panel |
| 3 | DevTools > Application | Local and session storage empty; no identity value in any URL of the history except the surrogate ids you typed yourself |

## G. Populated data (tracking server, browser A, admin)

Needs the tracking fixtures. Automated in
`web/admin/e2e/identity-populated.spec.ts`.

| # | Step | Expected |
|---|------|----------|
| 1 | Open **Visitor Profiles** | 5 rows, each named by an 8-character shortened id that links to the record; the full id is not on the page |
| 2 | Find the row with 8 fingerprints (`qa-shift`) | Redirects 8, Fingerprints 8, Regenerations 7, **Critical risk**, score 90; the **Risk** column comes before **Risk score** |
| 3 | Find the `qa-bot` row | **High risk** with score 95: the level is what the server decided (client-reported identity alone never reaches critical); the console does not turn 95 into "critical" |
| 4 | Open **Fingerprints** | 12 rows; Provider reads `thumbmark` / `noop` followed by **Client-reported**, `fingerprint_pro` without it; Confidence is `0.5` (`0` for `noop`) although `0.9` was posted - a plain number, never a percentage |
| 5 | Filter **Risk level** = High; then **Provider** = noop as well | 3 rows (two of `qa-shift`, `qa-bot`); then "No matching fingerprints"; **Clear filters** restores 12 |
| 6 | Type `/admin/visitor-profiles?sort_by=current_risk_score&sort_direction=desc` | `qa-bot` (95, High) first, `qa-shift` (90, Critical) second |
| 7 | Type `/admin/fingerprints?page=2&page_size=5` | Rows 6-10, "Page 2 of 3"; **Next** and **Previous** change `page` in the address and send one request each |
| 8 | Open **IP Addresses** | One row `127.0.0.0/24` with the word "network"; Redirects = number of events posted; `127.0.0.1` appears nowhere on the page |
| 9 | Inspect the three list responses | Visitor: `id, primary_fingerprint_id?, first_seen_at, last_seen_at, redirect_count, known_fingerprint_count, known_ip_count, regeneration_attempt_count, current_risk_score, current_risk_level`. Fingerprint: `id, visitor_profile_id?, provider, confidence, first_seen_at, last_seen_at, redirect_count, current_risk_score, current_risk_level`. IP: `id, ip_coarse, first_seen_at, last_seen_at, redirect_count, current_risk_score, current_risk_level`. Times are epoch seconds; an absent optional is absent, never `null` |
| 10 | Open the `qa-shift` profile | One request; cards Redirects 8, Known fingerprints 8, Regeneration attempts 7; Risk "Critical risk", then "Score 90"; sections say "8 in total", "1 in total", "8 in total", are closed and say "Not loaded. ..." |
| 11 | Hover the section titles; then open **Fingerprints** | No request on hover; one request `.../fingerprints?page=1&page_size=25`; 8 rows, levels 4 x Low, 1 x Medium, 2 x High, 1 x Critical |
| 12 | Open **Events** | 8 rows: time, link `qa-risk`, risk, an em-dash for the referrer |
| 13 | Follow the link of the Critical fingerprint | Its page: Provider `thumbmark` **Client-reported**, Confidence `0.5`; Risk "Critical risk", "Score 90" and the note "Low-confidence identity: ... not verified by the server ..."; Signals: Bot **Yes**, the other flags **No**; **Fingerprint regenerations**: one row, a time and nothing else |
| 14 | Open **IP networks** there and follow the record link | The network's page: `127.0.0.0/24`, "This is a network, not one visitor's address"; **Visitor profiles** lists all 5 and leads back to `qa-shift` |
| 15 | In **Fingerprints**, filter **Provider** = fingerprint_pro and open the row (`qa-f3`) | No "Client-reported", no low-confidence note |
| 16 | Open **Events** there | Referring site `https://news.example` as text, not a link; no path, no query |
| 17 | Post the `qa-v3` event a second time, then reload that page | Redirects 2; each signal is still shown once |
| 18 | **Audit Log**, **Action** = `visitor.related` | One row per session for the `qa-shift` id, result `ok`, no field names |
| 19 | Browser B (`qa-reader`, created on this server): type the address of the `qa-shift` profile and of each list | "Not available - Your role does not include the identity explorer."; no identity request; API: `403 not_authorized` on every identity route |
| 20 | Search every response and every page for `_hash`, for 64 hex digits, for `qa-v`, `qa-f`, `qa-s` and for `127.0.0.1` in identity answers | Not found: no stored digest, no raw visitor id or fingerprint value, no full address, no salt |

Known gaps at the time of writing (reported against Task 06.0; the matching e2e
cases are `test.fixme`): a fingerprint's **risk reasons** are always empty
("No risk reasons recorded." even under a critical level); a visitor's
**Networks** count stays 0 unless it was the first visitor ever seen from that
network; `fingerprint.get` repeats the signal set once per event (the console
shows each once).

## H. Tracking (tracking server)

| # | Step | Expected |
|---|------|----------|
| 1 | Before any event is posted: dashboard, **Analytics Overview**, a link's page | Tracking-fed cards and the visitors section read "Not collected yet"; `tracking` is `{"available":false}` in `.../analytics/overview`, `.../analytics/links` and `.../analytics/links/<slug>` - enabled is not enough, at least one row must exist |
| 2 | After the fixtures: `GET .../analytics/links` | `tracking` is `{"available":true}`; `qa-calm`: `unique_visitors` 3, `unique_fingerprints` 3, `unique_ips` 1, `suspicious_pct` 0; `qa-risk`: 2 / 9 / 1 / about 55.6 |
| 3 | Open **Analytics Overview** > link analytics list, then `qa-risk` | The same numbers in the "in range" columns and on the cards; no "Not collected yet"; a link without events shows `0`, as a number |
| 4 | Dashboard | The tracking-fed cards are numbers, not "Not collected yet" |
| 5 | The server without tracking (sections A-F), same pages | "Not collected yet" everywhere; `tracking` is `{"available":false}` |
| 6 | Post an event with the header `Sec-GPC: 1`, another with `DNT: 1` (new `visitor_id` and `fingerprint` each) | `204` like any other post; no new visitor, fingerprint or event afterwards |
| 7 | Post an event for a slug that does not exist | `204`; no new row |
| 8 | Post with `"collected_at":"123"` (a string), with `"provider":"acme"`, without `Content-Type: application/json` | `400`, `400`, `415`; the answer repeats nothing that was sent |
| 9 | Post a body with `"fingerprint_hash":"<64 hex digits>"` | Ignored: the value appears in no response |
| 10 | `GET http://127.0.0.1:<PUBLIC>/admin/api/v1/visitor-profiles` | Not `200`: the public listener serves no admin route |
| 11 | Search the server log for the salt value | Not found |

Known gaps at the time of writing (reported against Task 06.0; `test.fixme` in
the e2e spec): the dashboard's identity cards (unique visitor profiles,
fingerprints, IPs, suspicious, bot-like, regeneration attempts) and the
suspicious-events chart stay `0` / empty although `tracking.available` is `true`;
the **Visitor profiles** section of a link's page stays empty ("No visitors
recorded for this link") although the summary counts unique visitors; the
per-link "in range" tracking figures do not follow the date range (they count
everything recorded).

## Cleanup

Stop the server(s) and delete `<dir>` (one per server). Close browser B's profile
or private window.

## Human-escalation paths

- A full IP address, a `*_hash` key or a 64-digit hex value in any response, page,
  log line or audit row: stop and report to the security owner; do not paste the
  value.
- A read-only session answered `200` on any of the fifteen identity routes or on
  `…/analytics/links/{slug}/visitors`: a broken-access-control defect (T-167).
- An identity read by an admin that leaves no audit row within the same window, or
  an audit row that repeats a filter value: report against T-174.
- A row, a page or a response that shows a posted `visitor_id` or `fingerprint`
  value, or a visitor / fingerprint row created by a post that carried `Sec-GPC: 1`
  or `DNT: 1`: stop and report to the security owner (T-206, T-214).
- A client-reported fingerprint (`thumbmark`, `noop`) shown without
  "Client-reported", or with a level above what the server sent: report against
  T-204.
