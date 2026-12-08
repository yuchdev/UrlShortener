#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include <boost/beast/http/verb.hpp>

#include "url_shortener/commands/command_descriptor.hpp"

namespace url_shortener
{
namespace admin
{

/**
 * @brief The literal template token for the single captured path parameter of a
 * **path-template** route (Task 04.0, T-157).
 *
 * A route whose @ref AdminListRoute::path / @ref AdminObjectRoute::path /
 * @ref AdminMutationRoute::path contains exactly one path segment equal to this
 * token (`{slug}`) is a **template** route: the matcher splits the request path
 * on `/`, matches every literal segment by exact string equality, and captures
 * the one token segment, which is percent-decoded exactly once and validated as
 * a slug before any command runs (ADR 0004 §7). Exact (non-template) routes
 * take precedence over template routes. One named parameter segment per
 * template is supported; literal segments may follow it (e.g.
 * `/admin/api/v1/analytics/links/{slug}/events` in Task 04.0/02).
 */
constexpr const char* k_admin_slug_token = "{slug}";

/**
 * @brief One declared filter on a list route: a wire query-parameter name and
 * the command argument it maps to (review follow-up items 1/3).
 *
 * The mapping is pure data, so the generic list adapter carries no per-command
 * logic (contract C1): a route declares which filters it accepts and how each
 * maps to a command arg, and the adapter/translator forward only those.
 */
struct AdminListFilter
{
    ///< Wire query-parameter name the client sends (e.g. `short_code`). Must be
    ///< one of @ref adminFilterNames so the shared @ref AdminFilter parser can
    ///< validate its value.
    std::string param;

    ///< Command argument name this filter maps to (e.g. `q`). Several filters
    ///< may share one @ref arg when @ref fold is set.
    std::string arg;

    ///< When `true`, this filter is **folded** into @ref arg together with
    ///< every other filter that targets the same @ref arg: at most one of a
    ///< fold group may be supplied (otherwise `400 invalid_request`), and the
    ///< single supplied value is forwarded under @ref arg. When `false`, the
    ///< filter maps one-to-one to @ref arg.
    bool fold = false;
};

/**
 * @brief A declarative description of one admin list route -> command mapping
 * (review follow-up items 1/3; the recipe later Tasks 03.0-08.0 reuse).
 *
 * The generic list adapter (@ref AdminCommandEndpoints) owns **no** per-command
 * knowledge; each route is described entirely by this plain struct (data, not
 * callbacks):
 * - @ref command: the registry command the route runs.
 * - @ref sort_allowlist: the `sort_by` fields this list accepts.
 * - @ref filters: the accepted filter set and how each maps to a command arg
 *   (including fold groups, so the link-list `q` fold is route configuration,
 *   not adapter code).
 * - @ref accepts_time_range plus the `*_arg` fields: whether the route accepts
 *   `from`/`to`/`bucket`/`timezone` and how they map.
 *
 * The accepted query-parameter set for a route is **exactly** the pagination
 * keys (`page`, `page_size`), the sort keys (`sort_by`, `sort_direction`), this
 * route's declared @ref filters, and — when @ref accepts_time_range — the four
 * time-range keys. ANY other parameter name, **including a shared-vocabulary
 * filter the route does not declare**, is `400 invalid_request` exactly like an
 * unknown parameter.
 *
 * @par Registration recipe (Tasks 03.0-08.0)
 * Build an @ref AdminListRoute literal and pass it to
 * @ref AdminCommandEndpoints::registerListRoute. For example, a hypothetical
 * analytics list with a time range:
 * @code
 * AdminListRoute route;
 * route.method = boost::beast::http::verb::get;
 * route.path = "/admin/api/v1/link-analytics";
 * route.command = "analytics.timeseries";
 * route.sort_allowlist = {"bucket"};
 * route.filters = {{"short_code", "short_code", false}};
 * route.accepts_time_range = true;  // from/to/bucket/timezone -> same arg
 * names
 * @endcode
 */
struct AdminListRoute
{
    ///< HTTP method the route matches (typically `verb::get`).
    boost::beast::http::verb method = boost::beast::http::verb::get;

    ///< The path the route matches. Either an **exact** path (e.g.
    ///< `/admin/api/v1/url-pairs`, no `{slug}` token), or a **template** path
    ///< carrying exactly one @ref k_admin_slug_token segment (e.g.
    ///< `/admin/api/v1/analytics/links/{slug}/referrers`). A template list
    ///< route is matched segment-wise (Task 04.0/02 reuses this for the
    ///< per-link paged reads); the captured, validated slug is forwarded under
    ///< @ref path_param_arg.
    std::string path;

    ///< Command argument the captured `{slug}` segment is injected as, for a
    ///< **template** path. Ignored for an exact path. Must be non-empty and
    ///< must not collide with any declared @ref filters arg (the path value is
    ///< authoritative and can never be overridden by a query parameter of the
    ///< same name; such a collision throws at registration).
    std::string path_param_arg = "slug";

    ///< Registry list command executed for the route (e.g. `link.list`).
    std::string command;

    ///< Per-list allowed `sort_by` fields.
    std::vector<std::string> sort_allowlist;

    ///< Declared filters: the only filter names this route accepts, with their
    ///< command-arg mapping and fold rules.
    std::vector<AdminListFilter> filters;

    ///< When `true`, the route also accepts `from`/`to`/`bucket`/`timezone` and
    ///< forwards them under the `*_arg` names below; when `false`, any of those
    ///< four keys is rejected as an unknown parameter.
    bool accepts_time_range = false;

    ///< Command arg the `from` key maps to when @ref accepts_time_range.
    std::string from_arg = "from";

    ///< Command arg the `to` key maps to when @ref accepts_time_range.
    std::string to_arg = "to";

    ///< Command arg the `bucket` key maps to when @ref accepts_time_range.
    std::string bucket_arg = "bucket";

    ///< Command arg the `timezone` key maps to when @ref accepts_time_range.
    std::string timezone_arg = "timezone";

    ///< When `true`, this route belongs to the **identity rate class** (Task
    ///< 05.0, T-178): it is throttled by the tighter per-session
    ///< `--admin-identity-rate-limit` budget instead of the generic read
    ///< budget, and every invocation (success or `not_authorized`) emits one
    ///< bounded, values-free identity read-audit row (T-174).
    bool identity = false;

    ///< For an identity route, the audited `target_type`
    ///< (`visitor`/`fingerprint`
    ///< /`ip`); empty otherwise. Recorded in the read-audit row, never a hash.
    std::string identity_target_type;

    ///< Constant command arguments injected on every call (name → raw value),
    ///< e.g. the `relation` discriminator wired per declared `visitor.related`
    ///< route. Injected after the captured path parameter; a constant never
    ///< collides with a query parameter (those are rejected as unknown).
    std::vector<std::pair<std::string, std::string>> constant_args;
};

/**
 * @brief The built-in `GET /admin/api/v1/url-pairs` -> `link.list` route
 * descriptor (ADR 0004 §7).
 *
 * Declares the link-list filter set (`status`, `tag`, `campaign` map
 * one-to-one; `q`, `short_code`, `target_domain` fold mutually-exclusively into
 * `q`) and the link-list sort allowlist, with no time range. Shared by
 * @ref AdminCommandEndpoints and the translator tests so the wire contract is
 * defined once.
 * @return The url-pairs list route descriptor.
 */
AdminListRoute urlPairsListRoute();

/**
 * @brief One declared filter on a single-object read route: a wire
 * query-parameter name and the command argument it maps to.
 *
 * Pure data (like @ref AdminListFilter), so the generic object adapter carries
 * no per-command logic (contract C1). Object routes have no fold groups: each
 * declared filter maps one-to-one to a command arg and is forwarded under
 * @ref arg when present.
 */
struct AdminObjectFilter
{
    ///< Wire query-parameter name the client sends (e.g. `slug`).
    std::string param;

    ///< Command argument name this filter maps to (e.g. `slug`).
    std::string arg;
};

/**
 * @brief A declarative description of one admin **single-object** read route ->
 * command mapping (Task 02.0 review follow-up item 1; ADR 0004 §7).
 *
 * The counterpart to @ref AdminListRoute for endpoints whose command returns a
 * single result object rather than a paged list (e.g.
 * `GET /admin/api/v1/analytics/overview` -> `analytics.overview`). The
 * command's `result_json` object is returned as the response body **unchanged**
 * (validated to be a JSON object, else `500 internal_error`); there is no
 * pagination, sort or @ref PageResponse reshaping.
 *
 * The accepted query-parameter set for an object route is **exactly** this
 * route's declared @ref filters plus — when @ref accepts_time_range — the four
 * time-range keys (`from`/`to`/`bucket`/`timezone`). ANY other parameter name
 * is `400 invalid_request`, exactly like a list route. `timezone` is accepted
 * and validated but **not** forwarded to the command (bucketing stays UTC this
 * milestone, plan C3); `from`/`to`/`bucket` are forwarded under the `*_arg`
 * names.
 */
struct AdminObjectRoute
{
    ///< HTTP method the route matches (typically `verb::get`).
    boost::beast::http::verb method = boost::beast::http::verb::get;

    ///< The path the route matches. Either an **exact** path (e.g.
    ///< `/admin/api/v1/analytics/overview`, no `{slug}` token), or a
    ///< **template** path carrying exactly one @ref k_admin_slug_token segment
    ///< (e.g. `/admin/api/v1/url-pairs/{slug}`). A template object route is
    ///< matched segment-wise; the captured, validated slug is forwarded under
    ///< @ref path_param_arg.
    std::string path;

    ///< Command argument the captured `{slug}` segment is injected as, for a
    ///< **template** path. Ignored for an exact path. Must be non-empty and
    ///< must not collide with any declared @ref filters arg (the path value is
    ///< authoritative; such a collision throws at registration).
    std::string path_param_arg = "slug";

    ///< Registry command executed for the route (e.g. `analytics.overview`).
    std::string command;

    ///< Declared filters: the only filter names this route accepts, each mapped
    ///< one-to-one to a command arg.
    std::vector<AdminObjectFilter> filters;

    ///< When `true`, the route also accepts `from`/`to`/`bucket`/`timezone`,
    ///< forwarding `from`/`to`/`bucket` under the `*_arg` names (timezone is
    ///< validated but not forwarded); when `false`, any of those four keys is
    ///< rejected as an unknown parameter.
    bool accepts_time_range = false;

    ///< Command arg the `from` key maps to when @ref accepts_time_range.
    std::string from_arg = "from";

    ///< Command arg the `to` key maps to when @ref accepts_time_range.
    std::string to_arg = "to";

    ///< Command arg the `bucket` key maps to when @ref accepts_time_range.
    std::string bucket_arg = "bucket";

    ///< When `true`, this object route belongs to the **identity rate class**
    ///< (Task 05.0, T-178): throttled by `--admin-identity-rate-limit` and
    ///< read-audited values-free (T-174), like the identity list routes.
    bool identity = false;

    ///< For an identity route, the audited `target_type`
    ///< (`visitor`/`fingerprint`
    ///< /`ip`); empty otherwise. Never a hash.
    std::string identity_target_type;
};

/**
 * @brief The built-in `GET /admin/api/v1/analytics/overview` ->
 * `analytics.overview` route descriptor (ADR 0004 §6/§7).
 *
 * Declares the `slug`/`link_id` filters (mapped one-to-one to the command's
 * `slug`/`link_id` args) and enables the time range (`from`/`to`/`bucket`
 * forwarded; `timezone` validated-only).
 * @return The analytics-overview object route descriptor.
 */
AdminObjectRoute analyticsOverviewObjectRoute();

/**
 * @brief A declarative description of one admin **mutation** route -> command
 * mapping (Task 04.0, T-162/T-164; the recipe later Tasks reuse for write
 * surfaces).
 *
 * The write counterpart to @ref AdminObjectRoute: a `PATCH`/`POST` route whose
 * JSON request body is translated into command args and run against the one
 * registry as the session-derived caller. Like every admin route it is pure
 * data — the adapter holds **no** per-command logic (contract C1):
 * - @ref method is `patch` or `post`;
 * - @ref path is an exact or @ref k_admin_slug_token template path;
 * - the captured, validated `{slug}` is forwarded under @ref path_param_arg;
 * - the body must be a JSON object parsed with the sanctioned scanner, capped
 *   at @ref max_body_bytes, with its members forwarded verbatim as command args
 *   (the command's `ArgSpec` rejects any it does not declare — the transport
 *   never drops or renames a field), and a body member named @ref
 * path_param_arg is refused (the path value is authoritative);
 * - exactly **one** @ref command runs (there is no transport-side command
 *   multiplexing/discriminator: contract C1). For the url-pairs PATCH surface
 *   this is `link.update`, whose `enabled` member performs the identical status
 *   transition and cache invalidation as `link.disable`/`link.enable` (both go
 *   through `LinkCommandService` -> `ILinkStore::update`), so enable/disable
 * are covered by one route and one command.
 *
 * Authorization stays the registry's (`link.update` is `Permission::write`, so
 * a read-only session is refused with `not_authorized` inside
 * `CommandRegistry::execute`); CSRF / `Content-Type: application/json` /
 * `Host`/`Origin` are enforced by `AdminSessionMiddleware` before route
 * resolution; the per-session mutation rate budget (separate from the read
 * budget) is applied before body parsing or dispatch; and the registry emits
 * exactly one `admin_audit_log` row per attempt (success and denial) with no
 * argument values.
 */
struct AdminMutationRoute
{
    ///< HTTP method the route matches; must be `verb::patch` or `verb::post`.
    boost::beast::http::verb method = boost::beast::http::verb::patch;

    ///< The exact or @ref k_admin_slug_token template path the route matches.
    std::string path;

    ///< Command argument the captured `{slug}` segment is injected as, for a
    ///< template path. Must be non-empty. A body member of the same name is
    ///< rejected `400 invalid_request` (the path value is authoritative).
    std::string path_param_arg = "slug";

    ///< The single registry command the route runs (e.g. `link.update`). No
    ///< transport-side command selection (contract C1).
    std::string command;

    ///< Maximum accepted request-body size in bytes, enforced **before** JSON
    ///< parsing. A larger body is `400 invalid_request` with no command run.
    ///< Small (16 KiB) — well under the args scanner's 64 KiB outer bound.
    std::size_t max_body_bytes = 16384;
};

/**
 * @brief A declarative description of one admin **job** route -> command
 * mapping (Task 08.0 subtask 02; the `POST /admin/api/v1/exports/{kind}` export
 * surface, ADR 0004 §7 addendum).
 *
 * The third mutation-class route kind, for `POST` endpoints whose command runs
 * as a **job** (`export.analytics`/`export.events`/`link.export`) and whose
 * response is therefore the accepted-job envelope `202 {id,state}` — unlike the
 * `AdminMutationRoute` kind, which returns a command result object and treats a
 * job response as an internal error. Like every admin route it is pure data
 * (the adapter holds no per-command logic, contract C1):
 * - `CSRF` / `Content-Type: application/json` / `Host`/`Origin` / session are
 *   enforced by `AdminSessionMiddleware` before route resolution;
 * - the per-session **mutation** rate budget is applied before body parsing
 *   (G9/T-232), so a burst of export POSTs hits `429 rate_limited`;
 * - the body is a size-capped JSON object parsed with the sanctioned scanner,
 *   its members forwarded **verbatim** as command args (the command's `ArgSpec`
 *   rejects any it does not declare — the transport never drops or renames a
 *   field);
 * - a `path` member is **refused** `400 invalid_request` (the admin runtime is
 *   inline-only; it carries no `allow_paths`, D1/G4);
 * - the command is submitted on the one process-wide `JobRunner`; a full queue
 *   returns `busy` (`503`) with no record, and the accepted job id is recorded
 *   in the @ref ExportJobRegistry with @ref required_permission + the owner
 *   session (D3) before the `202 {id,state}` envelope is rendered.
 */
struct AdminJobRoute
{
    ///< HTTP method the route matches; always `verb::post` for the export
    ///< surface.
    boost::beast::http::verb method = boost::beast::http::verb::post;

    ///< The exact path the route matches (no path token; e.g.
    ///< `/admin/api/v1/exports/analytics`).
    std::string path;

    ///< The single registry job command the route submits (e.g.
    ///< `export.analytics`). No transport-side command selection (contract C1).
    std::string command;

    ///< The permission a later `GET /exports/{id}` result read must satisfy,
    ///< recorded in the @ref ExportJobRegistry at submit (D3): `read` for
    ///< `export.analytics`/`link.export`, `write` for `export.events`
    ///< (raw-event results are Admin-only end to end). This is the route's
    ///< declared retrieval gate, independent of the command's own
    ///< `permission_for` raise.
    commands::Permission required_permission = commands::Permission::read;

    ///< Maximum accepted request-body size in bytes, enforced BEFORE JSON
    ///< parsing. A larger body is `400 invalid_request` with no command run.
    std::size_t max_body_bytes = 16384;
};

/**
 * @brief The `POST /admin/api/v1/exports/analytics` -> `export.analytics` job
 * route (`read`; aggregate export; Task 08.0 subtask 02).
 * @return The analytics export job route descriptor.
 */
AdminJobRoute exportAnalyticsJobRoute();

/**
 * @brief The `POST /admin/api/v1/exports/url-pairs` -> `link.export` job route
 * (`read`; reused url-pair export; Task 08.0 subtask 02).
 * @return The url-pairs export job route descriptor.
 */
AdminJobRoute exportUrlPairsJobRoute();

/**
 * @brief The `POST /admin/api/v1/exports/redirect-events` -> `export.events`
 * job route (retrieval gate `write`; raw-event export is Admin-only; Task 08.0
 * subtask 02).
 * @return The redirect-events export job route descriptor.
 */
AdminJobRoute exportRedirectEventsJobRoute();

/**
 * @brief The built-in `GET /admin/api/v1/settings` -> `system.info` object
 * route descriptor (ADR 0004 §9, Task 08.0 subtask 02).
 *
 * Read-only Settings view: no filters, no time range, no body. The command's
 * `system.info` result (version, allowlisted backend names, the non-secret
 * shortener subset, and the D5 `privacy` sub-object) is returned verbatim.
 * @return The settings object route descriptor.
 */
AdminObjectRoute settingsObjectRoute();

/**
 * @brief The built-in `GET /admin/api/v1/url-pairs/{slug}` -> `link.get {slug}`
 * template object route descriptor (ADR 0004 §7, Task 04.0).
 *
 * Reads a single link by its captured slug (`read` permission). Carries no
 * filters and no time range; the only input is the path `{slug}`.
 * @return The url-pair detail template object route descriptor.
 */
AdminObjectRoute urlPairDetailRoute();

/**
 * @brief The built-in `PATCH /admin/api/v1/url-pairs/{slug}` -> `link.update`
 * mutation route descriptor (ADR 0004 §7, Task 04.0, T-162/T-164).
 *
 * Applies a partial update to a link addressed by the captured slug (`write`
 * permission). The editable body fields are exactly `link.update`'s declared
 * args — `enabled`, `expires_at`, `tags`, `metadata`, `campaign`; `target_url`,
 * the slug, and `redirect_type` are **not** declared and so fail closed
 * (T-164). `enabled` covers enable/disable. An empty body (`{}`) is a well-
 * formed no-op update (it touches `updated_at` and returns the current view).
 *
 * @note **Disable-to-redirect window (T-161).** `enabled:false` disables the
 * link through `LinkCommandService` -> `ILinkStore::update`, whose cache-aside
 * contract invalidates the slug's cached copy. With the in-memory backend the
 * cache and the authoritative store are the same object, so a disable takes
 * effect on the public redirect path immediately. With a shared cache (Redis,
 * non-authoritative / fail-open) the invalidation `Delete` is best-effort: if
 * it is dropped (Redis outage/overflow) the public listener may keep serving
 * the stale (still-enabled) redirect until the cached entry's TTL expires —
 * that TTL is the documented worst-case staleness bound. The console must not
 * claim "disabled" from optimistic UI.
 *
 * @note **Last-write-wins (T-166).** `link.update` carries no `updated_at`/ETag
 * precondition, so two concurrent admin edits are last-write-wins. A partial
 * update only replaces the fields it names (updating `tags` does not clear
 * `campaign`), so unrelated fields are preserved; there is no silent merge loss
 * beyond a genuine concurrent replacement of the **same** field.
 *
 * @return The url-pair update mutation route descriptor.
 */
AdminMutationRoute urlPairUpdateRoute();

/**
 * @brief The `GET /admin/api/v1/analytics/links` -> `analytics.links` list
 * route (ADR 0004 §7, Task 04.0/02).
 *
 * Reuses the link-list filter set and sort allowlist and accepts the time range
 * (`from`/`to` scope the identity figures only). The list envelope carries the
 * top-level `tracking{available}` flag.
 * @return The analytics-links list route descriptor.
 */
AdminListRoute analyticsLinksListRoute();

/**
 * @brief The `GET /admin/api/v1/analytics/links/{slug}` -> `analytics.link`
 * template object route (per-link detail; accepts `from`/`to`).
 * @return The analytics-link detail template object route descriptor.
 */
AdminObjectRoute analyticsLinkDetailRoute();

/**
 * @brief The `GET /admin/api/v1/analytics/links/{slug}/timeseries` ->
 * `analytics.link_timeseries` template object route (accepts `from`/`to`/
 * `bucket`).
 * @return The analytics-link timeseries template object route descriptor.
 */
AdminObjectRoute analyticsLinkTimeseriesRoute();

/**
 * @brief The `GET /admin/api/v1/analytics/links/{slug}/referrers` ->
 * `analytics.link_referrers` template list route (accepts `from`/`to` +
 * paging).
 * @return The analytics-link referrers template list route descriptor.
 */
AdminListRoute analyticsLinkReferrersRoute();

/**
 * @brief The `GET /admin/api/v1/analytics/links/{slug}/visitors` ->
 * `analytics.link_visitors` template list route (paging only; masked rows).
 * @return The analytics-link visitors template list route descriptor.
 */
AdminListRoute analyticsLinkVisitorsRoute();

/**
 * @brief The `GET /admin/api/v1/analytics/links/{slug}/events` ->
 * `analytics.link_events` template list route (exact-slug recent events;
 * accepts `from`/`to`, `status_code`, paging; no client-chosen sort).
 * @return The analytics-link events template list route descriptor.
 */
AdminListRoute analyticsLinkEventsRoute();

/**
 * @brief The `GET /admin/api/v1/console-users` -> `user.list` route descriptor
 * (ADR 0004 §6/§7, Task 07.0).
 *
 * A plain paged list (no filters, no time range). The `sort_by` allowlist is
 * `username`/`created_at`; the enriched identity figures do not apply.
 * @return The console-users list route descriptor.
 */
AdminListRoute consoleUsersListRoute();

/**
 * @brief The `POST /admin/api/v1/console-users` -> `user.create` mutation route
 * descriptor (ADR 0004 §7, Task 07.0).
 *
 * Collection route (no path token): the body carries `username`, `password`
 * (secret), `role`. One command per route (no discriminator). `path_param_arg`
 * stays the default `slug` only as a non-colliding sentinel (no body member is
 * named `slug`); the username arrives in the body, not the path.
 * @return The console-users create mutation route descriptor.
 */
AdminMutationRoute consoleUsersCreateRoute();

/**
 * @brief The `PATCH /admin/api/v1/console-users/{username}` -> `user.set_role`
 * mutation route descriptor (ADR 0004 §7, Task 07.0).
 *
 * Template route: the `{username}` segment feeds the `username` arg; the body
 * carries `role` only. The body can never override the path username.
 * @return The console-user set-role mutation route descriptor.
 */
AdminMutationRoute consoleUserSetRoleRoute();

/**
 * @brief The `POST /admin/api/v1/console-users/{username}/reset-password` ->
 * `user.reset_password` mutation route descriptor (ADR 0004 §7, Task 07.0).
 *
 * Template route with a literal `reset-password` tail: the `{username}` segment
 * feeds the `username` arg; the body carries `password` (secret) only.
 * @return The console-user reset-password mutation route descriptor.
 */
AdminMutationRoute consoleUserResetPasswordRoute();

/**
 * @brief The `POST /admin/api/v1/console-users/{username}/disable` ->
 * `user.disable` mutation route descriptor (ADR 0004 §7, Task 07.0).
 * @return The console-user disable mutation route descriptor.
 */
AdminMutationRoute consoleUserDisableRoute();

/**
 * @brief The `POST /admin/api/v1/console-users/{username}/enable` ->
 * `user.enable` mutation route descriptor (ADR 0004 §7, Task 07.0).
 * @return The console-user enable mutation route descriptor.
 */
AdminMutationRoute consoleUserEnableRoute();

/**
 * @brief The literal template token for a captured identity surrogate id (Task
 * 05.0, ADR 0004 §7).
 *
 * A route whose path contains exactly one segment equal to this token (`{id}`)
 * captures and percent-decodes it once and validates it with
 * `storage::isValidIdentityId` (`^[0-9a-f]{32}$`) before dispatch — a hash (64
 * hex) or any non-id value is `400 invalid_request` with no command run. Reused
 * by subtask 02's fingerprint/ip routes.
 */
constexpr const char* k_admin_id_token = "{id}";

/**
 * @brief The `GET /admin/api/v1/visitor-profiles` -> `visitor.list` identity
 * list route (Admin-only; ADR 0004 §6/§7, Task 05.0).
 *
 * Belongs to the identity rate class (tighter budget + values-free read audit).
 * Sort allowlist: `last_seen_at`/`first_seen_at`/`redirect_count`/
 * `current_risk_score`; one exact-match `risk_level` filter; no free text.
 * @return The visitor-profiles list route descriptor.
 */
AdminListRoute visitorProfilesListRoute();

/**
 * @brief The `GET /admin/api/v1/visitor-profiles/{id}` -> `visitor.get`
 * identity object route (Admin-only; `{id}` token kind; ADR 0004 §7, Task
 * 05.0).
 * @return The visitor-profile detail object route descriptor.
 */
AdminObjectRoute visitorProfileDetailRoute();

/**
 * @brief The three `GET
 * /admin/api/v1/visitor-profiles/{id}/{events|fingerprints| ips}` ->
 * `visitor.related` identity routes (Admin-only; the `relation` arg is a
 * **constant** per route; ADR 0004 §6/§7, Task 05.0).
 * @return The three visitor-related route descriptors (events, fingerprints,
 * ips), each with its `relation` constant and the identity rate class set.
 */
std::vector<AdminListRoute> visitorProfileRelatedRoutes();

/**
 * @brief The `GET /admin/api/v1/fingerprints` -> `fingerprint.list` identity
 * list route (Admin-only; ADR 0004 §6/§7, Task 05.0 subtask 02).
 *
 * Belongs to the identity rate class (tighter budget + values-free read audit).
 * Sort allowlist: `last_seen_at`/`first_seen_at`/`redirect_count`/
 * `current_risk_score`/`confidence`; exact-match `provider` and `risk_level`
 * filters; no free text.
 * @return The fingerprints list route descriptor.
 */
AdminListRoute fingerprintsListRoute();

/**
 * @brief The `GET /admin/api/v1/fingerprints/{id}` -> `fingerprint.get`
 * identity object route (Admin-only; `{id}` token kind; ADR 0004 §7, Task 05.0
 * subtask 02).
 * @return The fingerprint detail object route descriptor.
 */
AdminObjectRoute fingerprintDetailRoute();

/**
 * @brief The three `GET /admin/api/v1/fingerprints/{id}/{events|ips|
 * regenerations}` -> `fingerprint.related` identity routes (Admin-only; the
 * `relation` arg is a **constant** per route; ADR 0004 §6/§7, Task 05.0).
 * @return The three fingerprint-related route descriptors.
 */
std::vector<AdminListRoute> fingerprintRelatedRoutes();

/**
 * @brief The `GET /admin/api/v1/ips` -> `ip.list` identity list route
 * (Admin-only; ADR 0004 §6/§7, Task 05.0 subtask 02).
 *
 * Belongs to the identity rate class. Sort allowlist: `last_seen_at`/
 * `first_seen_at`/`redirect_count`/`current_risk_score`; one exact-match
 * `risk_level` filter; coarse `ip_coarse` only (no `ip_hash`, no full IP).
 * @return The ips list route descriptor.
 */
AdminListRoute ipsListRoute();

/**
 * @brief The `GET /admin/api/v1/ips/{id}` -> `ip.get` identity object route
 * (Admin-only; `{id}` token kind; ADR 0004 §7, Task 05.0 subtask 02).
 * @return The IP detail object route descriptor.
 */
AdminObjectRoute ipDetailRoute();

/**
 * @brief The three `GET /admin/api/v1/ips/{id}/{events|fingerprints|visitors}`
 * -> `ip.related` identity routes (Admin-only; the `relation` arg is a
 * **constant** per route; ADR 0004 §6/§7, Task 05.0).
 * @return The three ip-related route descriptors.
 */
std::vector<AdminListRoute> ipRelatedRoutes();

}  // namespace admin
}  // namespace url_shortener
