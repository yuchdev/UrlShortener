# Console Screens

This document describes each page of the admin console. Routes listed below are
client-side TanStack Router routes defined in `web/admin/src/app/router.tsx`
(basepath `/admin`; the router writes path parameters as `$slug` / `$id`).
`/admin` itself redirects to `/admin/dashboard`. Every route except
`/admin/login` renders inside the layout (sidebar and top bar) behind the
session guard; without a session the guard redirects to `/admin/login`.

For the backing API routes see [admin-api.md](admin-api.md). For the source
layout see [react-architecture.md](react-architecture.md).

| Route | Page source (`web/admin/src/pages/`) | Navigation entry shown with |
|---|---|---|
| `/admin/login` | `LoginPage.tsx` | — |
| `/admin/dashboard` | `DashboardPage.tsx` | `analytics:read` |
| `/admin/analytics/overview` | `AnalyticsOverviewPage.tsx` | `analytics:read` |
| `/admin/url-pairs` | `UrlPairsPage.tsx` | `url_pairs:read` |
| `/admin/url-pairs/{slug}` | `LinkDetailPage.tsx` | — |
| `/admin/analytics/links` | `LinkAnalyticsPage.tsx` | — (reached from the link detail page) |
| `/admin/analytics/links/{slug}` | `LinkDetailPage.tsx` (the same page) | — |
| `/admin/visitor-profiles` | `VisitorProfilesPage.tsx` | `console_users:manage` |
| `/admin/visitor-profiles/{id}` | `VisitorProfileDetailPage.tsx` | — |
| `/admin/fingerprints` | `FingerprintsPage.tsx` | `console_users:manage` |
| `/admin/fingerprints/{id}` | `FingerprintDetailPage.tsx` | — |
| `/admin/ips` | `IpAddressesPage.tsx` | `console_users:manage` |
| `/admin/ips/{id}` | `IpAddressDetailPage.tsx` | — |
| `/admin/referrers` | `PlaceholderPage.tsx` (placeholder, no content yet) | `analytics:read` |
| `/admin/console-users` | `ConsoleUsersPage.tsx` | `console_users:manage` |
| `/admin/audit-log` | `AuditLogPage.tsx` | `console_users:manage` |
| `/admin/exports` | `ExportsPage.tsx` | `exports:create_aggregate` |
| `/admin/settings` | `SettingsPage.tsx` | `settings:read` |

All Admin-only pages and their navigation entries follow the single UI hint
`console_users:manage`. These hints only decide what is shown; the server
authorizes every request.

## Global time range

The top bar holds the global time-range selector (presets: last 24 hours,
7 days, 30 days, 90 days; default: last 24 hours) and the timezone selector
(Local / UTC), together with the username, role badge and logout button. The
analytics pages additionally show a date-range picker (`DateRangePicker`) that
edits the same state and adds custom calendar ranges; on the Dashboard,
Analytics Overview and link detail pages it also offers the bucket (hour /
day / week). The selection lives in the URL (`range`, `from`, `to`, `bucket`,
`tz`) and follows the operator from page to page. A bucket that would need
more than 744 points for the range is disabled, which limits hourly buckets to
ranges of 31 days or less; a custom range over 366 days is shortened to the
last 366 days (the server's cap). Week buckets follow the Unix-epoch grid, so
they start on Thursday 00:00 UTC.

## Login

**Route:** `/admin/login`
**Source:** `src/pages/LoginPage.tsx`

A single form with username and password fields. On submit, calls
`POST /admin/api/v1/auth/login`. On success the app navigates to the fixed
default route `/admin/dashboard`; there is no caller-supplied return URL.

A login failure returns a generic error message; no field-level hint is given
(username existence is not disclosed). The login endpoint is rate-limited per
(peer, username) and per peer.

## Dashboard

**Route:** `/admin/dashboard`
**Source:** `src/pages/DashboardPage.tsx`

The post-login landing page, backed by `analytics.overview` for the global
time range. Shows:

- **Ten headline metrics**: redirects, successful redirects, failed
  redirects, unique visitor profiles, unique fingerprints, unique IPs, active
  URL pairs, suspicious events, bot events, fingerprint regeneration attempts.
  The tracking-fed ones read "Not collected yet" while `tracking.available`
  is `false`.
- **Redirects over time** and **Suspicious events over time** charts.
- **Top URL pairs** and **Top referrers** cards. `analytics.overview` carries
  no ranking, so both currently render a "Not available yet" state.
- An "Export analytics…" button.

Read-only and Admin users see the same page; it has no other actions.

## Analytics Overview

**Route:** `/admin/analytics/overview`
**Source:** `src/pages/AnalyticsOverviewPage.tsx`

The same `analytics.overview` data, grouped into sections:

- **Traffic volume**: redirects, successful, failed, active URL pairs, and the
  redirect series (zero-filled by the server within the requested range).
- **Unique identities**: visitor profiles, fingerprints, IPs.
- **Top links and referrers**: the two ranking cards (not available yet, as on
  the dashboard).
- **Security summary**: suspicious, bot and tampering events, fingerprint
  regeneration attempts, the suspicious-event series, and a "Recent suspicious
  events" card that holds no list yet.

`analytics.overview` returns eleven totals; this page shows all eleven. The
`tracking.available` flag controls whether tracking-fed figures show data or
"Not collected yet".

## URL Pairs

**Route:** `/admin/url-pairs`
**Source:** `src/pages/UrlPairsPage.tsx`

Server-paginated, sortable, filterable list backed by
`GET /admin/api/v1/url-pairs` (`link.list`). Columns: short code, target URL,
status, redirects, last redirect, created, updated. Filters: status, tag,
campaign, and a text search over short code or target URL. The status values
`all` and `deleted` are offered only with `url_pairs:write` (the server
requires Admin for them).

The short code opens the URL pair detail page. Row actions: "Analytics" (the
same page under `/admin/analytics/links/{slug}`), "Open short link", "Copy
short code", and, with `url_pairs:write`, "Disable" (behind a confirmation
dialog that names the slug) or "Enable". A row changes only after the server
has confirmed and the list has been refetched. There is no delete. An "Export
URL pairs…" button submits a `link.export` job with the current filters.

## Link Analytics (list)

**Route:** `/admin/analytics/links`
**Source:** `src/pages/LinkAnalyticsPage.tsx`

One row per link with its figures, backed by
`GET /admin/api/v1/analytics/links` (`analytics.links`), with the same
paging, sorting, filters and role rule as the URL-pair list. Columns: short
code, target URL, created, redirects (all time), unique visitors, unique IPs,
unique fingerprints and suspicious percentage (all four in range), last
redirect (all time), status. The tracking-fed columns read "Not collected
yet" while the answer's `tracking.available` is `false`. The short code opens
the link's detail page.

## URL Pair Detail and per-link analytics

**Routes:** `/admin/url-pairs/{slug}` and `/admin/analytics/links/{slug}`
**Source:** `src/pages/LinkDetailPage.tsx`

One page under two addresses. A slug that does not match the slug grammar is
reported as invalid without asking the server; an unknown one shows the
not-found state.

- **Link identity and metadata** (`link.get`), read-only. Slug, target URL and
  redirect type are immutable.
- **Admin-only actions** (`link.update`): an edit form for tags, metadata,
  campaign and expiry, and separate enable / disable actions; **disable**
  shows a confirmation dialog that names the slug. Nothing is shown as changed
  until the server confirms (no optimistic state). A read-only user, and
  anyone viewing a deleted link, gets the page without these controls.
- **Analytics for the global range**, backed by `analytics.link`,
  `analytics.link_timeseries`, `analytics.link_referrers`,
  `analytics.link_events` and `analytics.link_visitors`:
  - Summary: redirect count, unique visitors (if tracking is available), last
    redirect.
  - Time-series chart of redirects over the selected range.
  - Referring sites (origin only; paths are stripped).
  - Recent events table: time, status code, domain, referring site, user
    agent, event id. No `client_id_hash` for any role.
  - Visitor list (Admin-only): rows link to visitor profile pages. For any
    other session the list is replaced by an administrators-only note and no
    visitors request is sent; read-only users see only the aggregate
    unique-visitor count.
- An "Export this link…" button offers the analytics and redirect-event
  exports for this slug.

Untrusted string values (domain, referrer, user agent) are rendered as text
with hidden characters made visible.

## Visitor Profiles (Admin-only)

**Route:** `/admin/visitor-profiles`
**Source:** `src/pages/VisitorProfilesPage.tsx`

Paged list backed by `visitor.list`. Sortable by `last_seen_at`,
`first_seen_at`, `redirect_count` and `current_risk_score`. Filter by risk
level only (no free-text search). Each row shows:

- Opaque surrogate id (32-hex) and the primary fingerprint's surrogate id.
- First and last seen timestamps.
- Redirect, fingerprint, network and regeneration counts.
- Risk level badge (`RiskBadge`) and risk score.

The server answers a read-only session `403 not_authorized`; the UI sends no
request for such a user and shows a not-available panel.

## Visitor Profile Detail (Admin-only)

**Route:** `/admin/visitor-profiles/{id}`
**Source:** `src/pages/VisitorProfileDetailPage.tsx`

Detail view for one visitor profile backed by `visitor.get` and three
`visitor.related` calls (fingerprints, networks, events), each loaded only
while its section is open. Related sections are paged. The `{id}` is checked
against the surrogate grammar before any request. No stored hash is returned;
cross-references use surrogate ids.

## Fingerprints (Admin-only)

**Route:** `/admin/fingerprints`
**Source:** `src/pages/FingerprintsPage.tsx`

Paged list backed by `fingerprint.list`. Sortable by `last_seen_at`,
`first_seen_at`, `redirect_count`, `current_risk_score` and `confidence`;
filter by provider and risk level. Shows the surrogate id, the visitor
profile, provider, confidence, first/last seen, redirect count, risk level
and risk score.

## Fingerprint Detail (Admin-only)

**Route:** `/admin/fingerprints/{id}`
**Source:** `src/pages/FingerprintDetailPage.tsx`

Backed by `fingerprint.get`: provider, confidence, risk (the level first, then
the score and the reason codes), and the normalized, allowlisted signals (18
names maximum). Related sections (`fingerprint.related`): events, networks,
regeneration history. A client-reported fingerprint (`thumbmark`, `noop`) is
labelled as such, and its risk carries a note that it is a hint, not proof.

## IP Addresses (Admin-only)

**Route:** `/admin/ips`
**Source:** `src/pages/IpAddressesPage.tsx`

Paged list backed by `ip.list`; sortable like the visitor list, filter by risk
level only. Displays the coarse network (`ip_coarse`, IPv4 `/24` / IPv6
`/48`), first/last seen, redirect count, risk level and risk score. No full
IP, no IP hash for any role.

## IP Address Detail (Admin-only)

**Route:** `/admin/ips/{id}`
**Source:** `src/pages/IpAddressDetailPage.tsx`

Backed by `ip.get`: the coarse network, redirect count, first/last seen and
risk. Related sections (`ip.related`): events, fingerprints, visitors.

## Referrers (placeholder)

**Route:** `/admin/referrers`
**Source:** `src/pages/PlaceholderPage.tsx`

A navigation entry with a placeholder page; no referrer view is implemented.
Per-link referrers are on the link detail page.

## Console Users (Admin-only)

**Route:** `/admin/console-users`
**Source:** `src/pages/ConsoleUsersPage.tsx`

Lists all console users (backed by `user.list`). Actions: create a new user,
enable/disable, change role, reset password. All actions require Admin and go
through a dialog that names the target user.

- **Create**: username, password (not echoed), role (`admin` or `read-only`).
  The username is lower-cased and must match `^[a-z0-9][a-z0-9._-]{2,63}$`;
  `enable`, `disable` and `reset-password` are reserved. Password must be
  12-1024 bytes.
- **Disable/enable**: cannot disable the last active Admin.
- **Role change**: cannot demote the last active Admin to read-only.
- **Reset password**: revokes the target's sessions (so does a disable and a
  real role change).

A duplicate username returns `409 slug_conflict`; a last-admin refusal returns
`400 invalid_request`. Acting on one's own account (reset, disable, role
change) revokes the current session and the console returns to the login page.

## Audit Log (Admin-only)

**Route:** `/admin/audit-log`
**Source:** `src/pages/AuditLogPage.tsx`

Paged audit log backed by `audit.list`. Newest-first; no sort control and no
automatic refresh (a "Refresh" button). Filters: time range (`from`/`to`),
`user`, `action`, `result`, `target_type`, `target_id`. The text filters are
exact-match.

Columns: time (`occurred_at`), console user, transport, action, target type,
target id, result, source (presence only, from `source_present`; never the
hash), fields (names only), request id.

Viewing the audit log is itself audited.

## Exports

**Route:** `/admin/exports`
**Source:** `src/pages/ExportsPage.tsx`

Create and download data exports. Options: kind (analytics / URL pairs / raw
redirect events), the global date range, format (CSV or JSON for analytics
and redirect events; CSV or NDJSON for URL pairs), and an optional link slug
for the analytics and redirect-event exports. On submit, a job is created
(`202` with job id) and the page polls until it finishes. On completion, the
browser saves a file built from the inline `result.data` field.

The raw redirect-event export (`export.events`) is always Admin-only, with or
without a slug; the page offers it only with `exports:create_raw`. Read-only
users can create analytics and URL-pair exports only.

Export buttons also appear on the Dashboard and Analytics Overview pages
(analytics), the URL Pairs page (URL pairs) and the link detail page
(analytics and redirect events for that link).

Paths not covered by the automated browser suite (mocks and the manual
checklist only): a job lost on server restart; the `503 busy` answer.

## Settings (read-only)

**Route:** `/admin/settings`
**Source:** `src/pages/SettingsPage.tsx`

Read-only display backed by `system.info`. Shows the non-secret `privacy`
sub-object:

- `identity_retention_days` and `audit_retention_days`
- `coarse_ip_granularity` (IPv4 `/24`, IPv6 `/48`)
- `fingerprint_provider`
- `tracking_enabled`
- `masking` summary

Also shows the standard `system.info` fields (version, backend names, shortener
config), with the privacy notice. Secrets (salt, API key, DSNs, TLS paths,
data-dir paths, bind addresses) are never included.

There is no settings write path; `settings.set` does not exist.
