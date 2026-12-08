# Manual test checklist - Exports, privacy notice & settings (Task 08.0)

Scope: the export jobs (`export.analytics`, `link.export`, `export.events` behind
`POST /admin/api/v1/exports/{analytics|url-pairs|redirect-events}` and
`GET /admin/api/v1/exports/{id}`), the console's export controls
(`/admin/exports`, and the **Export…** buttons on the dashboard, the analytics
overview, URL pairs and a link's page), the privacy notice, and the read-only
settings page (`/admin/settings` over `GET /admin/api/v1/settings`). Covers
ADR 0004 §5-§11, rulings D1-D5 and threat-model findings T-219..T-233. The
automated counterparts are `web/admin/e2e/exports.spec.ts` (real server, real
browser) and the `admin__8x` backend tests; this list is what a person repeats
by hand.

## Environment / fixtures

1. Build the binary: `cmake --build cmake-build` (never reconfigure the dir) and
   the console: `npm run build` in `web/admin`.
2. Create a first admin in a fresh, owner-only data dir:
   `printf '%s\n' "<pw>" | cmake-build/url_shortener admin-create-first-admin \
   --username qa-admin --password-stdin --admin-data-dir <dir>`.
3. Start the server from a scratch directory (never the repo root), loopback
   only, with a SQLite link store and a salt made up on the spot:
   `URL_SHORTENER_ANALYTICS_HASH_SALT=<64 hex> cmake-build/url_shortener \
   --http-port <PUB> --http-bind-address 127.0.0.1 \
   --shortener-base-domain http://127.0.0.1:<PUB> --admin-enabled true \
   --admin-port <ADMIN> --admin-data-dir <dir> \
   --admin-assets-dir web/admin/dist --storage-config <storage.yaml>`.
4. Create two links (`qa-a`, `qa-b`) with `url_shortener serve-stdio` or the
   public API, then request them a few times on the public listener without
   following the redirect: `curl -s -o /dev/null http://127.0.0.1:<PUB>/qa-a`.
   Send one request with a referrer that has a path and a query string, one with
   `-H 'X-Forwarded-For: 203.0.113.77'`, and four whose user agent begins with
   `=`, `+`, `-` and `@` (e.g. `-A '=HYPERLINK("http://x","y")'`).
5. Sign in at `http://127.0.0.1:<ADMIN>/admin/` as `qa-admin` (browser A). Create
   a read-only user `qa-reader` under **Console Users** and sign in as it in a
   second profile or private window (browser B).
6. For the API steps log in with `POST …/admin/api/v1/auth/login`, keep the
   `admin_session` cookie and the `csrf_token`; every `POST` needs
   `Content-Type: application/json` and `X-CSRF-Token`.

## Exports page (browser A, admin)

| # | Step | Expected |
|---|------|----------|
| 1 | Open **Exports** from the navigation | Date range editor; **What to export** offers `Analytics (aggregate counts)`, `URL pairs`, `Redirect events (raw, masked)`; the limits line; the privacy notice, opened |
| 2 | Look for a file-path field or a "full IP" option | There is none |
| 3 | Analytics, CSV, **Start export** | "Export finished: N rows, … Saved as `url-shortener-analytics-<UTC time>Z.csv`"; the file is in the download folder; the button reads **Export again** |
| 4 | Open the file | Header `bucket_start,redirects,successful_redirects,failed_redirects,suspicious`; the `redirects` column adds up to the dashboard's **Redirects** for the same range |
| 5 | Switch the format to JSON and export again | A `.json` file that parses as an array of objects with the same five keys |
| 6 | Type `qa-a` into **Link (optional)** and export | Only that link's counts; typing `../x` instead is refused next to the field and the network panel shows no request |
| 7 | **URL pairs**, CSV | Header `full_url,slug`, one row per active link; the date range is not used |
| 8 | **URL pairs**, NDJSON | One JSON object per line with `target_url`, `slug`, `redirect_type`, `enabled`, `tags`, `metadata` |
| 9 | **Redirect events**, CSV, link `qa-a` | Header exactly `event_id,occurred_at,status_code,domain,referrer,user_agent`; one row per request of step 4 |
| 10 | In that file look at the referrer, and search for `203.0.113.77`, `_hash` and any 64-character hex value | The referrer is its origin only (`https://host`); none of the three is found |
| 11 | In that file look at the four user agents of step 4 | Each begins with an apostrophe (`'=HYPERLINK(…`, `'+…`, `'-…`, `'@…`); opened in a spreadsheet none is a formula |
| 12 | **Redirect events**, JSON, link field empty | An array whose objects have the six keys plus `slug`; no `client_id_hash` |
| 13 | Double-click **Start export** | One `POST` in the network panel, one file |
| 14 | While an export is shown as finished, wait 10 s with the network panel open | No further request to `/exports/…` |
| 15 | **Save again** | The same file once more, without a new request |
| 16 | Reload the page | The form is empty again; local and session storage are empty (DevTools > Application) |

## Export buttons on other pages (browser A)

| # | Step | Expected |
|---|------|----------|
| 1 | **Dashboard** > **Export analytics…** | Dialog "Export data" showing the page's range ("Date range: Last 24 hours, one row per hour"); **Start export** saves the CSV; **Close** returns focus to the button |
| 2 | Change the range on the dashboard to the last 7 days, export again | The dialog names the new range; the `POST` body carries `from`/`to` 7 days apart and `bucket` as selected |
| 3 | **URL Pairs**, filter by a tag, **Export URL pairs…** | The dialog lists the filters; the file holds only the matching links |
| 4 | Open a link, **Export this link…** | Both types offered; the link is fixed ("Link: qa-a"), with no field to change it |
| 5 | Start an export in a dialog and close the dialog at once | No further `GET /exports/…` after closing; nothing is saved |

## Failures

| # | Step | Expected |
|---|------|----------|
| 1 | Send about 2,100 requests to one link with a 500-character user agent (a shell loop), wait a few seconds, then export its **Redirect events** as JSON | "Export too large … there is no partial file" with "Choose a shorter date range, or export one link."; nothing is downloaded; no **Save again** |
| 2 | Export another link right after | Works |
| 3 | API: `POST …/exports/redirect-events` `{"format":"csv","from":0,"to":40000000}` | `400 invalid_request` "range exceeds 366 days" |
| 4 | API: `POST …/exports/analytics` `{"format":"csv","path":"/tmp/x.csv"}` | `400 invalid_request` "path argument is not supported"; no file appears on the server |
| 5 | API: 31 `POST …/exports/url-pairs` `{"format":"csv"}` in one session within a minute | The 31st is `429 rate_limited` with `Retry-After`; in the console the same state reads "Too many requests … Try again in N s." |
| 6 | Start an export, stop the server before it is read (or restart it and use **Check again** / a new export) | "Server unreachable" while it is down; after a restart the old job reads "Export no longer available … lost when the server restarts"; a new export works after signing in again |
| 7 | Stop the server, press **Start export** | "Server unreachable" with **Try again**; nothing is saved |
| 8 | API: `GET …/exports/j-999999` | `404 not_found` "export job not found" |
| 9 | API: `GET …/exports/<id>/download` and `GET …/exports/analytics` | `404` and `405`: there is no download route |

## Read-only user (browser B, `qa-reader`)

| # | Step | Expected |
|---|------|----------|
| 1 | Look at the navigation | **Exports** and **Settings** are there |
| 2 | Open **Exports** | Two types only (`Analytics`, `URL pairs`); the words "Redirect events" appear in no control |
| 3 | Export analytics and URL pairs | Both files are saved |
| 4 | Open a link > **Export this link…** | Only the analytics type; no type chooser |
| 5 | Watch the network panel through steps 2-4 | No request to `/exports/redirect-events` |
| 6 | API as `qa-reader`: `POST …/exports/redirect-events` `{"format":"csv"}` with its CSRF token | `403 not_authorized` |
| 7 | API as `qa-reader`: `GET …/exports/<id of a raw export qa-admin made>` | `403 not_authorized`; no `data` in the answer |
| 8 | API as `qa-admin`: `GET …/exports/<id of an export qa-reader made>` | `403 not_authorized`; a job is readable only from the session that started it |
| 9 | Browser B: start an export, then **Log out** while it runs | Login page; no further `/exports/…` request; signing in as another user shows an empty form |

## Settings page (both browsers)

| # | Step | Expected |
|---|------|----------|
| 1 | Open **Settings** | "Privacy and retention" first: tracking on/off, fingerprint provider, masking ("Coarse for every role"), IP addresses (/24 and /48 networks), the two retention windows in days; then "Short links" and "Server" |
| 2 | Compare with the start-up flags (`--admin-identity-retention-days`, `--admin-audit-retention-days`, `--fingerprint-provider`, `--fingerprint-tracking-enabled`) after a restart with other values | The page follows them |
| 3 | Look for anything to edit | No field, switch or save button; only **Refresh**; the network panel shows `GET …/settings` and nothing else |
| 4 | Search the page and the `GET …/settings` answer for the salt of step 3 of the fixtures, the admin password, `<dir>`, the storage file name and the word `salt` | None is found; the answer's keys are `version, backend, persistent, read_only, shortener, privacy` |
| 5 | Browser B | The same page; "Your access" reads Read-only |
| 6 | API: `POST …/settings` | `405` |

## Privacy notice

| # | Step | Expected |
|---|------|----------|
| 1 | Open **Visitor Profiles**, **Fingerprints**, **IP Addresses** and one record of each (admin) | "Privacy notice. Visitor data here is masked, but counts are exact and small groups are not hidden…" with **Details** |
| 2 | Open **Details** | Four points: what is stored (keyed hashes, the console's own ids, nothing raw), what is coarse (IP networks for every role), counts are exact (a small count or joined exports can point to one person), what exports contain |
| 3 | Open an export dialog, the Exports page and Settings | The notice is there; opened on the two pages |

## Audit log (browser A)

| # | Step | Expected |
|---|------|----------|
| 1 | **Audit Log**, filter **Target type** = `export` | For each export a request row (`export.analytics` / `export.events` / `link.export`, target id `j-N`, fields such as `format, from, slug, to`), a completion row (`export.analytics.completed` / `export.events.completed`, result `ok`) and - at most one per session and minute - `export.result.read` |
| 2 | Look for the link, the dates or the format you exported | Not there: argument names only |
| 3 | Filter **Console user** = `qa-reader`, **Action** = `export.events` | The refusal of step 6 above, result `not_authorized` |
| 4 | Repeat failure step 1, then filter **Action** = `export.events.failed` | A row with the error's name as result |

## Cleanup

Stop the server; delete `<dir>`, the scratch directory and the downloaded files
(they hold visitor data). Close browser B's profile or private window.

## Human-escalation paths

- A full IP address, a `*_hash` field, a 64-hex value or a fingerprint component
  in any exported file: stop and report to the security owner; do not attach the
  file.
- A raw redirect-event file obtained as a read-only user, or a job read from a
  session that did not start it: broken access control (T-219), not a glitch.
- A partial file after an over-cap failure, or a file written on the server:
  report against T-225/T-233.
- The salt, a key, a DSN or a path in the settings answer: report against T-229.
