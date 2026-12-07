# 01 - Backend URL Pairs CRUD

> Amended 2026-12-02 per ADR 0004 and the Task 04.0 threat model (T-157..T-166).

**Parent task:** 04.0 URL Pair List and URL Pair Analytics
**State:** ✅ Complete
**Depends on:** task 02.0 (route→command adapter, pagination, error envelope,
per-session list rate limiter, session/CSRF middleware)
**Blocks:** 03

## Objective

Expose the admin URL-pair **list / detail / enable / disable / update** surface
as a thin route→command adapter over the already-shipped Milestone 0006 `link.*`
registry commands. This subtask **owns two new declarative route kinds** the rest
of the milestone reuses: a **path-template** route (a `{slug}` segment captured
from the path) and a **mutation** route (a JSON body translated to command args).
There is **no** `UrlPairsAdminController` business logic, **no** `UrlPairAdminDto`,
and **no** `UrlPairsAdminRepository` (ADR 0004 §6, §7). Links are addressed by
**slug**, not a numeric id (ADR 0004 §6; 0006 decision D1 — no `id` arg is added
to `link.*`).

## Files to add / modify

```text
include/url_shortener/admin/http/admin_list_route.hpp   # add the template + mutation route descriptors
src/admin/http/admin_command_endpoints.cpp              # created by task 02.0; add template/mutation matching + register the routes below
include/url_shortener/admin/http/admin_command_endpoints.hpp  # add registerTemplateRoute / registerMutationRoute + the slug-decode helper
include/url_shortener/core/config.hpp                   # add the admin mutation-rate-limit config fields (below)
src/cli_parser.cpp                                      # parse --admin-mutation-rate-limit / --admin-mutation-rate-window-seconds
```

If the coder prefers an isolated translation unit to avoid merge churn in the
02.0 file, add `src/admin/http/admin_url_pairs_endpoints.{hpp,cpp}` and list both
in `ADMIN_SOURCES` in `sources.cmake` **(spec-level decision)**. Every new
`.cpp`/header is listed in `sources.cmake`; public headers live under
`include/url_shortener/admin/http/`.

## API contract (admin listener, loopback only)

```http
GET    /admin/api/v1/url-pairs
GET    /admin/api/v1/url-pairs/{slug}
PATCH  /admin/api/v1/url-pairs/{slug}
```

| Admin route | Kind | Registry command (reused 0006, unchanged) | Perm |
|---|---|---|---|
| `GET /admin/api/v1/url-pairs` | list | `link.list` | read (→write when `status` ∈ {`all`,`deleted`}) |
| `GET /admin/api/v1/url-pairs/{slug}` | template (object) | `link.get {slug}` | read |
| `PATCH /admin/api/v1/url-pairs/{slug}` | mutation (template) | `link.enable` / `link.disable` / `link.update` `{slug}` | write |

## New types (described, not implemented)

Extend the declarative adapter in `admin_list_route.hpp`. Signatures are
spec-level; `cpp-expert` finalizes them against the as-built structs.

1. **Path-template capture on the existing route descriptors.** A route whose
   `path` contains the single literal token `{slug}` is a template route. Add a
   `std::string path_param_arg` field (default `"slug"`): the captured segment is
   injected as this command argument, merged with the query-/body-derived args.
   `AdminObjectRoute`, a new `AdminTemplateListRoute` (same shape as
   `AdminListRoute` but path-templated), and `AdminMutationRoute` all support it.
2. **`AdminMutationRoute`** — a new declarative mutation route kind:
   - `boost::beast::http::verb method` (`patch` or `post`);
   - `std::string path` (template, e.g. `/admin/api/v1/url-pairs/{slug}`);
   - `std::string path_param_arg = "slug"`;
   - `std::size_t max_body_bytes` (small cap, below);
   - a declarative command selector: `std::string default_command`
     (`"link.update"`) plus an optional **boolean discriminator**
     `{ std::string field; std::string true_command; std::string false_command; }`
     (`{"enabled", "link.enable", "link.disable"}`). The discriminator fires
     **only when its `field` is the sole body member**; any additional member
     routes the whole body (including `enabled`) to `default_command`.
   - No per-command logic lives in the adapter: the selector is pure data
     (contract C1).
3. **Registration + matching helpers** on `AdminCommandEndpoints`:
   `registerTemplateRoute(...)`, `registerMutationRoute(AdminMutationRoute)`, a
   `decodeSlugSegment(std::string_view raw, std::string* out)` returning `false`
   on any rejected segment (below), and a matcher that splits the request path on
   `/`. Registration-time validation throws (`std::invalid_argument`) on a bad
   descriptor, matching the existing `registerListRoute`/`registerObjectRoute`
   guards (empty arg, duplicate param, duplicate method+path across **all** route
   tables, a template `path` without exactly one `{slug}` token).

## New config fields (mutation rate budget — T-162)

```text
ServerConfig::admin.admin_mutation_rate_limit            (uint64, default 30, 0 disables)
ServerConfig::admin.admin_mutation_rate_window_seconds   (uint32, default 60)
```

CLI flags `--admin-mutation-rate-limit` / `--admin-mutation-rate-window-seconds`,
named exactly like the existing `--admin-list-rate-limit` pair. A **separate,
smaller** budget so a read-heavy page cannot starve an operator's disable action,
and a flood of denied mutations cannot grow `admin_audit_log` at request rate.

## Requirements

### Path-template matching (T-157)

1. **Decode once.** The matcher splits the request path on `/`, matches every
   literal segment by exact string equality, and captures the single `{slug}`
   segment, which is **percent-decoded exactly once**. Segment count must match
   the template exactly; a trailing slash (an empty final segment) does **not**
   match (`404`).
2. **Reject hostile segments before any dispatch.** `decodeSlugSegment` rejects a
   captured segment that, before or after the single decode, contains `/`, `\`,
   `%` (a surviving/encoded separator), NUL, any control byte, or is a `.` / `..`
   dot-segment. The decoded value must then satisfy `isValidSlug`
   (`^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$`, 3..64 bytes). Any failure is
   `400 invalid_request` with **no command executed** — never a `404`-probe of
   the store with garbage, never a decode-twice. Reserved slugs are **not**
   special-cased (they cannot exist, so `link.get` returns `not_found`); only the
   grammar is applied.
3. **Precedence.** Exact (non-template) routes are matched before any template
   route; the `/url-pairs` list route therefore always wins over
   `/url-pairs/{slug}`. Template routes are disambiguated by segment count and
   literal tails, so a sub-resource (`.../{slug}/events`, 6 segments) can never be
   captured by the bare detail template (5 segments). `PATCH /url-pairs` (no slug)
   matches no template and is **not** mis-routed to the `{slug}` handler.
4. **Per-route method allowlist.** Each path shape has a method allowlist
   (`/url-pairs/{slug}` → `GET`, `PATCH`; sub-resources → `GET`). A request whose
   path matches a known shape but whose method does not is `405` with an `Allow`
   header listing that shape's methods; a path that matches no shape is the
   router terminal `404`.
5. The captured, validated slug is forwarded as the command's `path_param_arg`
   (`slug`). The adapter holds no per-command logic for the capture.

### Mutation route (T-162, T-164)

6. **Body parsing.** The PATCH body is read with the sanctioned command scanner
   (`commands/json_scan.hpp`, which already rejects duplicate members and
   NUL-in-string), capped at `max_body_bytes = 16384` (16 KiB — small, well under
   the args scanner's 64 KiB outer bound), and **must be a JSON object** (an
   array or scalar → `400 invalid_request`).
7. **Command selection (declarative).** A body of exactly `{"enabled": false}` →
   `link.disable {slug}`; `{"enabled": true}` → `link.enable {slug}`; any body
   with another member → `link.update {slug, ...body}`. The discriminator `field`
   (`enabled`) is consumed by the selection and **not** forwarded to
   `link.enable`/`link.disable` (whose ArgSpec is `{slug}` only); for
   `link.update` the whole body — including `enabled` — is forwarded.
8. **Unknown fields are rejected by the command, not dropped by the transport.**
   The adapter forwards every body member as a command arg; `link.update`'s
   ArgSpec rejects any member it does not declare (`invalid_request`), so unknown
   or out-of-scope fields are rejected, never silently ignored. In particular
   `target_url`, `redirect_type`, and any slug-rename member are **not** declared
   by `link.update` and so fail closed — the adapter must **never** forward them
   to any command (see the editable-field set below).
9. **The path `slug` cannot be overridden by the body.** A body member named
   `slug` (or the configured `path_param_arg`) is rejected with
   `400 invalid_request`; the path value is authoritative.

### Editable field set (T-164 — enumerated from the `link.update` descriptor)

`link.update` (`src/commands/link_update_command.cpp`) accepts exactly, besides
the required addressing `slug`:

| Body field | Type | PATCH semantics |
|---|---|---|
| `enabled` | bool | set enabled/disabled |
| `expires_at` | nullable timestamp | absent = untouched · `null` = clear · value = replace |
| `tags` | string list | present (incl. `[]`) replaces the whole set; absent = untouched |
| `metadata` | string map | present (incl. `{}`) replaces the whole map; absent = untouched |
| `campaign` | nullable object (`name`,`source`,`medium`,`term`,`content`,`id`) | absent = untouched · `null` = clear · object = replace |

**`target_url` and the slug are immutable through the console in this Task.**
`link.update` declares neither, and no slug-rename arg exists; the UI renders
target URL and slug read-only (subtask 03). `redirect_type` is likewise not a
`link.update` field and is not accepted. **Enable/disable** map to `link.enable` /
`link.disable` (slug-only). **Delete and restore are OUT of scope for this Task**
— the plan's write promise is the disable action. `link.delete` / `link.restore`
remain reachable via CLI/TUI (the `link.*` registry commands are unchanged); they
are simply not wired to an admin HTTP route here.

### Rate limiting (T-162) and audit (T-163)

10. **Mutations count against the per-session mutation budget.** Before any body
    parse or command dispatch, a matched mutation route passes through a
    per-session `allowRequest` check keyed on the **session id** (never the
    shared loopback peer) against the separate mutation budget (new config
    fields above). Over budget → `429 rate_limited` with `Retry-After`, **no
    command run**. This reuses the existing owned `IRateLimiter` mechanism from
    task 02.0 with a second bucket/limit; a limit of `0` disables it.
11. **Authorization stays in the registry.** `link.update`/`enable`/`disable`
    carry `Permission::write`; a read-only (`ControlSet::User`) session is
    refused inside `CommandRegistry::execute` (`AccessGuard::requireWrite`) with
    `not_authorized` and **no side effect**. The adapter adds no permission check
    of its own (ADR 0004 §5; contract C6). CSRF / `Content-Type: application/json`
    / `Host`/`Origin` are enforced by `AdminSessionMiddleware` for every mutating
    verb under `/admin/api/v1/*` **before** route resolution (as built); this
    subtask adds nothing there.
12. **Audit is automatic and bounded.** The registry emits exactly one
    `AuditRecord` per mutating attempt — success **and** `not_authorized` denial
    — through `admin::PersistentAuditSink` (task 01.0), carrying
    actor/action/target(=slug)/outcome/request-id and **no** argument values
    (contract C6/C7). This subtask adds no bespoke audit writer. Audit-table
    growth from denied attempts is bounded by the per-session mutation budget
    (requirement 10); a lost audit write never fails the committed mutation
    (the failure is surfaced via `PersistentAuditSink::failure_count()`,
    asserted in subtask 04).

### List and detail

13. **List.** `GET /url-pairs` forwards the shared query params to `link.list`
    via task 02.0's query↔`args_builder` translation (contract C3):
    `page/page_size` → `offset = (page-1)*page_size` / `limit = page_size`
    (`1..500`); `sort_by` → `sort` (`created_at|slug|updated_at`, else
    `invalid_request`); `sort_direction` → `order` (`asc|desc`); the
    `q`/`short_code`/`target_domain` fold into `link.list`'s `q`; `status`/`tag`/
    `campaign` map one-to-one. `PageResponse.total` = command `total`.
14. **List columns** come from the `link.list` item body plus its per-item
    `stats` sub-object, which `link.list` **already** emits (`Link::Stats`): slug,
    target URL, created/updated at, status, `Redirect Count`
    (`stats.total_redirects`), `Last Redirect` (`stats.last_accessed_at`). **No
    N+1, no new command.** `Unique Visitors` is **not** a column of this
    operational list — it is an analytics column on `analytics.links` (subtask
    02).
15. **Detail.** `GET /url-pairs/{slug}` forwards the captured slug to
    `link.get {slug}` and renders the command result through the command bridge
    as a single object.

## Constraints

- The adapter holds no per-endpoint error switch; failures render through
  `makeApiErrorResponse` + the as-built command error-code → HTTP table
  (`src/commands/error_codes.cpp`). The error vocabulary is the as-built command
  codes — an invalid field is `invalid_request`, not `validation_error` (ADR
  0004 §7; contract C4) — plus the transport codes `not_authenticated` / `csrf_failed`
  / `unsupported_media_type` / `rate_limited`.
- Links are addressed by **slug** everywhere; the `{slug}` grammar is enforced
  before dispatch (requirement 2). No numeric `id` is accepted.
- No direct storage access to links; all list/get/mutate go through the registry
  (ADR 0004 §6).

## Tests / success criteria

- [ ] A corpus of hostile `{slug}` values (`..`, `a/b`, `a%2fb`, `a%00`, a
      trailing slash, a 65-byte segment, a control byte, `admin`) each yields
      `400 invalid_request` with **no** command executed; `PATCH /url-pairs` with
      a body is not mis-routed to the `{slug}` handler.
- [ ] A wrong method on a known path (`DELETE /url-pairs/{slug}`) returns `405`
      with an `Allow` header; an unknown path returns the terminal `404`.
- [ ] `GET /url-pairs` returns a paginated, sortable `PageResponse`, searchable
      by slug and target, backed by `link.list` with no N+1 for Redirect Count /
      Last Redirect; `GET /url-pairs/{slug}` returns the `link.get` result.
- [ ] `PATCH /url-pairs/{slug}` `{"enabled":false}` disables the link for an
      Admin session and is refused with `not_authorized` (no side effect) for a
      read-only session; `{"target_url":"http://evil"}` returns `invalid_request`
      and performs no mutation.
- [ ] N rapid PATCHes from one session trip `429 rate_limited` with `Retry-After`
      and run no command; a read-only session's repeated disables are both
      `not_authorized` and rate-capped.
- [ ] A successful disable writes one `admin_audit_log` row via
      `PersistentAuditSink` with no argument values (asserted in subtask 04).
