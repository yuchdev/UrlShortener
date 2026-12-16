#pragma once

#include <cstdint>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <boost/asio/ip/address.hpp>
#include <boost/beast/http/verb.hpp>

#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/admin/http/admin_query_translator.hpp"
#include "url_shortener/admin/http/export_job_registry.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/handler_types.hpp"
#include "url_shortener/storage/i_rate_limiter.hpp"

namespace url_shortener
{

namespace commands
{
class CommandRegistry;
struct scan_result;
}  // namespace commands

namespace admin
{

class PersistentAuditSink;

/**
 * @brief The admin listener's generic route -> command adapter for list routes
 * (ADR 0004 §7), the foundation later tasks register their list surfaces into.
 *
 * A thin transport adapter (contract C1): it holds **no** per-command logic. A
 * route is described entirely by a declarative @ref AdminListRoute descriptor
 * (command name, sort allowlist, accepted filter set + arg mapping + fold
 * rules, and whether it accepts the time-range keys and how they map). For each
 * matched route the adapter parses the query string into the shared query
 * primitives
 * (@ref PageRequest, @ref AdminFilter, @ref TimeRange), translates them into a
 * `commands::args_builder` via @ref AdminQueryTranslator using only the
 * descriptor's data, runs the named command against the one registry as the
 * session-derived caller, and renders the result as the shared @ref
 * PageResponse envelope (or the command's error through the as-built error-code
 * -> HTTP table). Registration is append-only: later Tasks 03.0-08.0 build an
 * @ref AdminListRoute and call @ref registerListRoute; the mechanics here do
 * not change (see @ref AdminListRoute for the recipe).
 *
 * **Accepted parameters are per route.** The accepted query-parameter set for a
 * route is exactly the pagination keys, the sort keys, that route's declared
 * filters, and — when the route accepts a time range — the four time-range
 * keys. ANY other name, including a shared-vocabulary filter the route does not
 * declare, is `400 invalid_request` exactly like an unknown parameter.
 *
 * Every query parameter is treated as untrusted: the adapter percent-decodes
 * once (via `http::parse_query_string`), caps the parameter count, rejects
 * duplicate and unknown parameter names, and relies on the primitives to bound
 * each value's length/charset. It never concatenates into SQL and never logs a
 * parameter value.
 *
 * **Per-session rate limit (security review T-150).** Before any parsing or
 * command work, each matched admin read route — **both** list routes and
 * single-object routes — is rate-limited by one owned `IRateLimiter` keyed on
 * the **session id** (never the peer — all loopback peers share one address).
 * Over the configured limit yields `429 rate_limited` in the common envelope
 * (with the admin security headers applied by the router) and no command runs.
 * The limiter's memory is bounded (fixed-window buckets with amortised sweep +
 * hard cap). A limit of `0` disables the throttle. The limit/window come from
 * the `--admin-list-rate-limit` / `--admin-list-rate-window-seconds` flags
 * (named for the first read surface; they govern every admin read route).
 *
 * **Thread-safety (admin thread vs public thread).** The admin listener runs on
 * its own `io_context`/thread, so a registered command here (e.g. `link.list`)
 * executes on the admin thread while the public listener serves redirects/REST
 * from the **same** process-wide link store. The objects this adapter reaches
 * concurrently are safe as-is:
 * - the link store / `IMetadataRepository` read by the list command's lister is
 *   documented thread-safe for concurrent read/write (the in-memory adapter
 *   guards every method with a `shared_mutex`; the SQL adapter opens a fresh
 *   session per operation, so no connection is shared across threads);
 * - the admin `CommandRegistry` is a **separate** registry object from the
 *   public one (built by the one builder with admin options) and is touched
 * only by the admin thread; its descriptors are immutable after construction;
 * - the owned list rate limiter is only ever reached from the admin thread, but
 *   @ref InMemoryRateLimiter is internally synchronised regardless;
 * - the audit sink is reached only from the admin thread (list is a read
 * command and emits no mutation audit anyway).
 *
 * **Write-path thread-safety audit (Task 04.0, mutation routes).** A mutation
 * route (`PATCH /admin/api/v1/url-pairs/{slug}` -> `link.update`) now runs on
 * the admin thread while the public thread serves redirects and REST writes
 * against the **same** process-wide link store and cache. The write path was
 * re-audited and needs no new synchronization here:
 * - the command reaches `app::LinkCommandService::UpdateLink` ->
 *   `ILinkStore::update`, the one serialized write entry point. The in-memory
 *   `IMetadataRepository` guards every method (read and write) with a
 *   `shared_mutex`, so an admin `update` and a concurrent public `findBySlug`
 *   cannot tear; the SQL adapter opens a fresh SOCI session per operation, so
 * no connection is shared across the admin and public threads;
 * - cache-aside invalidation happens **inside** `ILinkStore::update` (the
 *   store's own `Delete`/`invalidateCache`), which is internally synchronised
 *   and fail-open, so the admin write and a public cache read do not race on a
 *   shared adapter object this adapter owns (T-161);
 * - the process-wide `app::LinkBackend::store()` singleton returns a stable
 *   `ILinkStore&` for the whole run; the holder is only swapped at
 *   startup/teardown, never while request threads run (shared contract C10);
 * - the slug grammar / reserved-slug helpers (`isValidSlug`) and the args
 *   builder are pure/stateless, so they are reentrant across threads;
 * - the owned mutation rate limiter (@ref mutation_limiter_) is reached only
 *   from the admin thread and is internally synchronised regardless;
 * - the audit sink is reached only from the admin thread (one row per attempt
 *   is emitted by the registry, best-effort).
 * A concurrency test toggles admin disable/enable in a loop while the public
 * side resolves and updates the same store, with non-vacuous assertions.
 *
 * No new synchronization is required for the list route; a future admin command
 * that writes shared non-thread-safe state must add its own.
 *
 * **Path-template and mutation routes (Task 04.0, T-157).** A route whose path
 * carries the single @ref k_admin_slug_token segment is matched segment-wise:
 * the request path is split on `/`, literal segments compared by exact string
 * equality, and the one `{slug}` segment captured and percent-decoded **exactly
 * once**. Exact (non-template) routes take precedence over templates; a
 * trailing slash (empty final segment) does not match. The captured segment is
 * rejected
 * (`400 invalid_request`, before any command or store access) when it contains
 * `/`, `\`, `%` (a surviving/encoded separator), NUL, a control byte, is a `.`/
 * `..` dot-segment, is empty or over-long, or fails `isValidSlug`. A path that
 * structurally matches a known template shape but whose method is not in that
 * shape's allowlist is `405` with an `Allow` header; a path matching no shape
 * falls through to the router terminal (`404`). Reserved slugs are **not**
 * special-cased: a grammatically valid reserved slug reaches `link.get`, which
 * returns `not_found` (they cannot exist). The captured value maps to the
 * route's declared `path_param_arg` and can never be overridden by a query or
 * body member of the same name (that collision is rejected).
 *
 * Lifetime: **co-owns** the `CommandRegistry`, the clock and the optional audit
 * sink through `std::shared_ptr`, so none can be destroyed while this object is
 * alive. The clock member is declared before the owned limiters that borrow it,
 * so it is released after them. Owns its translator, route table and rate
 * limiters. Move-constructible so it can be composed into @ref AdminRouter.
 */
class AdminCommandEndpoints
{
public:
    /**
     * @brief Co-owns the registry, builds the owned read and mutation
     * rate limiters over @p clock, and registers the built-in routes for this
     * milestone: `GET /admin/api/v1/url-pairs` -> `link.list`,
     * `GET /admin/api/v1/analytics/overview` -> `analytics.overview`,
     * `GET /admin/api/v1/url-pairs/{slug}` -> `link.get` (template object), and
     * `PATCH /admin/api/v1/url-pairs/{slug}` -> `link.update` (mutation).
     * @param registry The one command registry (admin runtime); co-owned, must be non-null.
     * @param admin The admin config; the read/mutation rate-limit/window values
     * are copied. Not retained by reference.
     * @param clock Clock the owned rate limiters use for their fixed windows;
     * co-owned, must be non-null. Inject a shared `ManualClock` to drive the
     * windows deterministically in tests.
     * @param audit_sink Sink used to write the bounded `audit.read`
     * audit-of-audit row for the `GET /admin/api/v1/audit-log` route (T-198)
     * and the bounded values-free identity read-audit rows (T-174); may be
     * null (then no audit row is written, e.g. in unit tests). Co-owned when set.
     * @param ip_hash_salt HMAC salt used to hash the peer address into the
     * `source_ip_hash` of an identity read-audit / audit-of-audit row (Task
     * 05.0, T-174). The **same** salt and the **same** mechanism
     * (`analytics::ClientIdHasher`) the login/`permission_denied` audit rows
     * use — not a second hashing scheme. A secret: never logged, and the
     * derived hash (not the raw peer) is all that is ever stored. Empty
     * disables the hash (the row then carries no `source_ip_hash`, e.g. in unit
     * tests); copied, not retained by reference.
     * @throws std::invalid_argument when @p registry or @p clock is null.
     */
    AdminCommandEndpoints(std::shared_ptr<commands::CommandRegistry> registry,
                          const AdminConfig& admin,
                          std::shared_ptr<const IClock> clock,
                          std::shared_ptr<PersistentAuditSink> audit_sink = nullptr,
                          std::string ip_hash_salt = {});

    /**
     * @brief Registers a declarative list route (the later-task extension point).
     *
     * Registration-time validation (fail-fast; a bad descriptor is a
     * programming error, so this throws at composition): a filter with an empty
     * `arg`, two filters sharing a `param`, a time-range route with any empty
     * time-range arg name, or a method+path already registered on **either**
     * route table all throw.
     * @param route The route descriptor (method/path/command/sort allowlist/
     * filters/time-range mapping); copied into the route table.
     * @throws std::invalid_argument when @p route fails the validation above.
     */
    void registerListRoute(AdminListRoute route);

    /**
     * @brief Registers a declarative single-object read route (ADR 0004 §7).
     *
     * Same strict, per-route accepted-parameter rule, session gate, per-session
     * rate limit, and security-header choke point as a list route; the
     * command's `result_json` object is returned unchanged (validated to be a
     * JSON object, else `500 internal_error`). Same registration-time
     * validation as
     * @ref registerListRoute (empty `arg`, duplicate `param`, time-range route
     * with an empty time-range arg name, duplicate method+path across both
     * route tables) — all throw.
     * @param route The object route descriptor; copied into the route table.
     * @throws std::invalid_argument when @p route fails the validation above.
     */
    void registerObjectRoute(AdminObjectRoute route);

    /**
     * @brief Registers a declarative mutation route (`PATCH`/`POST` -> one
     * command; Task 04.0 extension point).
     *
     * Registration-time validation (fail-fast; a bad descriptor is a
     * programming error, so this throws at composition): a method other than
     * `patch`/`post`, an empty `command`, an empty `path_param_arg`, a
     * `max_body_bytes` of `0`, a template `path` without exactly one `{slug}`
     * token, or a method+path already registered on **any** route table all throw.
     * @param route The mutation route descriptor; copied into the route table.
     * @throws std::invalid_argument when @p route fails the validation above.
     */
    void registerMutationRoute(AdminMutationRoute route);

    /**
     * @brief Registers a declarative job route (`POST /exports/{kind}` -> a job
     * command; Task 08.0 subtask 02 extension point).
     *
     * Registration-time validation (fail-fast; a bad descriptor is a
     * programming error): a method other than `post`, an empty `command`, a
     * `max_body_bytes` of `0`, or a method+path already registered on any route
     * table all throw. A job route's path is always exact (the export paths carry no token).
     * @param route The job route descriptor; copied into the route table.
     * @throws std::invalid_argument when @p route fails the validation above.
     */
    void registerJobRoute(AdminJobRoute route);

    /**
     * @brief Percent-decodes a captured `{slug}` path segment exactly once and
     * validates it as a slug, fail-closed (Task 04.0, T-157; CWE-22/CWE-20).
     *
     * The single slug boundary for every template route. Rejects @p raw when,
     * before or after the single percent-decode, it contains `/`, `\`, `%`
     * (a surviving/encoded separator), NUL or any control byte; when it is the
     * `.` or `..` dot-segment; when it is empty or longer than the decode
     * bound; or when the decoded value fails `isValidSlug`
     * (`^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$`). On success @p out holds the
     * decoded, validated slug and the function returns `true`. No store/command
     * access happens here; a `false` maps to `400 invalid_request`. Reserved slugs are
     * **not** special-cased (only the grammar is applied).
     * @param raw The captured, still-encoded path segment (one `/`-delimited
     * segment of the request path).
     * @param[out] out Receives the decoded, validated slug on success;
     * untouched on failure. Must be non-null.
     * @return `true` with @p out set when @p raw decodes to a valid slug;
     * `false` on any rejected segment.
     */
    static bool decodeSlugSegment(std::string_view raw, std::string* out);

    /**
     * @brief Percent-decodes a captured path segment once, rejects hostile
     * bytes, and validates it against a registered path-token KIND's grammar
     * (Task 05.0 `{id}` + Task 07.0 `{username}` generalization of
     * @ref decodeSlugSegment, ADR 0004 §7).
     *
     * The template matcher supports one token of any **registered** kind plus
     * literal tails. The shared decode (single percent-decode; rejection of a
     * surviving `/`, `\`, `%`, NUL, control byte, or `.`/`..` dot-segment; the
     * decode-length bound) is identical for every kind; only the final grammar
     * predicate differs and is selected by @p kind from the one token-kind
     * table. Adding a new kind is a single table entry, never a change to this
     * adapter (e.g. Task 05.0 adds `{"id", isValidIdentityId}`). The `username`
     * kind does **not** case-fold: an upper-case segment fails the canonical
     * lower-case grammar and is rejected (the reserved routing words
     * `enable`/`disable`/`reset-password` are rejected too).
     * @param kind The registered token-kind name (the inner text of a template
     * `{...}` segment, e.g. `"slug"` or `"username"`). An unregistered kind
     * returns `false`.
     * @param raw The captured, still-encoded path segment.
     * @param[out] out Receives the decoded, validated value on success;
     * untouched on failure. Must be non-null.
     * @return `true` with @p out set when @p raw decodes to a value accepted by
     * @p kind's grammar; `false` on any rejected segment or unknown kind.
     * TODO: [16.12.2026][Yurii] Make sure whether @p or `@p`
     */
    static bool decodeTokenSegment(std::string_view kind, std::string_view raw, std::string* out);

    /**
     * @brief Dispatches one already-session-authorized admin request to a
     * registered list route, if any matches.
     *
     * @param req The incoming admin request (session already validated by the middleware).
     * @param config Server configuration threaded to the response helpers.
     * @param is_tls `true` on a TLS admin connection.
     * @param caller The session-derived caller; `control_set` is the sole
     * authorization input the registry reads.
     * @param session_id The authenticated session id, used only as the
     * per-session rate-limit key; never logged, never placed in a command.
     * @param peer The TCP peer address, used only to compute the audit
     * `source_ip_hash` for an identity read-audit row (Task 05.0, T-174); never
     * an authorization input and never stored raw. `std::nullopt` (or an empty
     * salt) leaves the row's `source_ip_hash` absent.
     * @return The rendered response when @p req matches a registered list route
     * (method + path); `std::nullopt` when no list route matches (the router
     * then continues to its next stage / terminal 404).
     */
    [[nodiscard]] std::optional<http::BeastResponse> dispatch(
        const http::BeastRequest& req,
        const ServerConfig& config,
        bool is_tls,
        const commands::CallerContext& caller,
        const std::string& session_id,
        const std::optional<boost::asio::ip::address>& peer = {}) const;

private:
    /**
     * @brief A captured, validated template path parameter forwarded as a
     * command argument (e.g. `{arg="slug", value="abc"}`).
     */
    struct PathCapture
    {
        ///< The command argument name the value is injected under
        ///< (`AdminMutationRoute::path_param_arg` etc.).
        std::string arg;

        ///< The decoded, `isValidSlug`-validated captured segment.
        std::string value;
    };

    /**
     * @brief Runs the rate-limit -> parse -> translate -> execute -> render
     * pipeline for a matched list route.
     * @param route The matched route.
     * @param req The incoming request.
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param caller The session-derived caller.
     * @param session_id The per-session rate-limit key.
     * @param capture The captured template path parameter to inject, or
     * `nullptr` for an exact route.
     * @param source_ip_hash The pre-computed hashed peer for an identity
     * read-audit row (empty when no peer/salt); written only for an identity
     * route.
     * @return The fully-rendered response (success page, rate-limit `429`, or
     * error envelope).
     */
    http::BeastResponse runListRoute(const AdminListRoute& route,
                                     const http::BeastRequest& req,
                                     const ServerConfig& config,
                                     bool is_tls,
                                     const commands::CallerContext& caller,
                                     const std::string& session_id,
                                     const PathCapture* capture,
                                     const std::string& source_ip_hash) const;

    /**
     * @brief Runs the rate-limit -> parse -> build-args -> execute -> render
     * pipeline for a matched single-object route.
     * @param route The matched object route.
     * @param req The incoming request.
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param caller The session-derived caller.
     * @param session_id The per-session rate-limit key.
     * @param capture The captured template path parameter to inject, or
     * `nullptr` for an exact route.
     * @param source_ip_hash The pre-computed hashed peer for an identity
     * read-audit row (empty when no peer/salt); written only for an identity
     * route.
     * @return The fully-rendered response (the command's object body,
     * rate-limit `429`, or error envelope).
     */
    http::BeastResponse runObjectRoute(const AdminObjectRoute& route,
                                       const http::BeastRequest& req,
                                       const ServerConfig& config,
                                       bool is_tls,
                                       const commands::CallerContext& caller,
                                       const std::string& session_id,
                                       const PathCapture* capture,
                                       const std::string& source_ip_hash) const;

    /**
     * @brief Runs the mutation pipeline for a matched mutation route:
     * mutation-rate-limit -> reject query params -> body-size cap -> scan body
     * object -> forward members as args (rejecting a `path_param_arg` override)
     * -> execute as the session caller -> render the result object.
     * @param route The matched mutation route.
     * @param req The incoming request (its body is the command args source).
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param caller The session-derived caller (authorization is the
     * registry's).
     * @param session_id The per-session mutation-rate-limit key.
     * @param capture The captured template path parameter to inject, or
     * `nullptr` for an exact mutation route.
     * @return The fully-rendered response (the updated object body,
     * `400`/`429`/ error envelope).
     */
    http::BeastResponse runMutationRoute(const AdminMutationRoute& route,
                                         const http::BeastRequest& req,
                                         const ServerConfig& config,
                                         bool is_tls,
                                         const commands::CallerContext& caller,
                                         const std::string& session_id,
                                         const PathCapture* capture) const;

    /**
     * @brief Runs the `GET /admin/api/v1/audit-log` -> `audit.list` route
     * (Task 07.0), a bespoke read route because of its privacy-reduced
     * projection source and its mandatory audit-of-audit write (T-198).
     *
     * Honours the same read rate limit as every admin read route, accepts
     * EXACTLY the declared parameters (paging keys, `from`/`to`, and the five
     * exact-match filters `user`/`action`/`result`/`target_type`/`target_id`) —
     * any other name, including `sort_by`, is `400 invalid_request` — forwards
     * them to the Admin-only `audit.list` command as the session-derived
     * caller, and reshapes the result into the shared @ref PageResponse. A
     * successful or `not_authorized`-denied read writes at most ONE bounded,
     * values-free `audit.read` row per session per window via @ref audit_sink_
     * (reading the trail must not flood it); a `400` (bad parameters, before
     * the command ran) writes nothing.
     * @param req The incoming request.
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param caller The session-derived caller (`manage_users` gate is the
     * registry's; `principal` is the audit-of-audit `console_user`).
     * @param session_id The per-session rate-limit AND audit-of-audit dedup
     * key.
     * @param source_ip_hash The pre-computed hashed peer written into the
     * audit-of-audit row's `source_ip_hash` (empty when no peer/salt); never
     * the raw peer.
     * @return The fully-rendered response (success page, `400`/`429`/error
     * envelope).
     */
    [[nodiscard]] http::BeastResponse runAuditListRoute(const http::BeastRequest& req,
                                                        const ServerConfig& config,
                                                        bool is_tls,
                                                        const commands::CallerContext& caller,
                                                        const std::string& session_id,
                                                        const std::string& source_ip_hash) const;

    /**
     * @brief Runs the `POST /admin/api/v1/exports/{kind}` job pipeline for a
     * matched
     * @ref AdminJobRoute (Task 08.0 subtask 02).
     *
     * Mutation-rate-limit -> reject query params -> body-size cap -> scan body
     * object -> refuse a `path` member (inline-only, D1/G4) -> forward members
     * verbatim as args -> execute as the session caller -> on acceptance record
     * the job's owner/permission in @ref export_jobs_ (D3) and write a
     * values-free submit audit row (D4) -> render `202 {id,state}`. A `busy`
     * runner is `503`, a read-only `export.events` is `403 not_authorized`.
     * @param route The matched job route (command + retrieval permission).
     * @param req The incoming request (its body is the command args source).
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param caller The session-derived caller (authorization is the
     * registry's).
     * @param session_id The per-session mutation-rate-limit key, the export-job
     * owner, and the audit dedup subject.
     * @param source_ip_hash The pre-computed hashed peer for the submit audit
     * row (empty when no peer/salt); never the raw peer.
     * @return The fully-rendered response
     * (`202`/`400`/`403`/`429`/`503`/error).
     */
    [[nodiscard]] http::BeastResponse runJobRoute(const AdminJobRoute& route,
                                                  const http::BeastRequest& req,
                                                  const ServerConfig& config,
                                                  bool is_tls,
                                                  const commands::CallerContext& caller,
                                                  const std::string& session_id,
                                                  const std::string& source_ip_hash) const;

    /**
     * @brief Runs the bespoke `GET /admin/api/v1/exports/{id}` export-result
     * read with the D3 ownership/permission re-check (Task 08.0 subtask 02;
     * T-219).
     *
     * Read-rate-limited, then the registry check runs BEFORE the job store is
     * touched: @ref ExportJobRegistry::authorize re-checks the recorded owner
     * **principal** (so a new session of the same user still reads the job) and
     * the recorded permission against the caller's **current** role (so a
     * demotion revokes a raw-event result). Every refusal — unknown/evicted id,
     * a job owned by another principal, or an insufficient role — answers one
     * uniform `404 not_found` (byte-identical apart from the request id) so the
     * response is no existence oracle (ids are sequential), and writes a
     * bounded values-free denied retrieval audit row so probing is visible.
     * Only on success does it run `job.get {id}`, write the one-shot terminal
     * completion/failure audit row (D4, @ref writeTerminalExportAudit) and the
     * values-free successful retrieval row, then return the record body (incl.
     * `result.data`) verbatim.
     * @param job_id The validated `j-`-prefixed job id from the path.
     * @param req The incoming request.
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param caller The session-derived caller (its role is the current-role
     * check and its principal the ownership check).
     * @param session_id The reader's session id (the retrieval-audit dedup
     * key).
     * @param source_ip_hash The pre-computed hashed peer for the audit rows
     * (empty when no peer/salt).
     * @return The fully-rendered response (`200` record / `404` / `429`).
     */
    [[nodiscard]] http::BeastResponse runExportResultRoute(const std::string& job_id,
                                                           const http::BeastRequest& req,
                                                           const ServerConfig& config,
                                                           bool is_tls,
                                                           const commands::CallerContext& caller,
                                                           const std::string& session_id,
                                                           const std::string& source_ip_hash) const;

    /**
     * @brief Writes the one-shot values-free completion/failure audit row (D4)
     * for a terminal export job, admin-side so the row carries the job id, and
     * reports whether the result body may now be returned.
     *
     * A job body cannot know its own `j-` id (allocated after the factory
     * runs), so completion/failure auditing lives here, where the id is known;
     * this also audits the reused `link.export` without touching that shared
     * command. Reads the record's top-level `state` (and, on a terminal state,
     * the `result` row count or the `error` code) off @p record, claims the
     * registry's three-state latch (@ref ExportJobRegistry::beginTerminalAudit)
     * so repeated polls never duplicate the row, appends `<command>.completed`
     * (result `ok`, `{"rows":n}`) or `<command>.failed` (result the error-code
     * name), then settles the latch on the append's success (@ref
     * ExportJobRegistry::settleTerminalAudit).
     *
     * Fail-closed on the audit (close-review L1): the latch is advanced to
     * `written` only after a *successful* append, so a transient append failure
     * reverts the latch and this returns `false`; the caller must then withhold
     * the body (503) so the next read retries the row rather than returning the
     * body with the completion/failure row permanently missing. A concurrent
     * reader that finds the latch mid-write likewise gets `false`.
     *
     * Argument NAMES only; the job id and row count are identifiers/counts,
     * never argument values.
     * @param job_id The job id (the row's `target_id`).
     * @param record The scanned `job.get` record (its top-level members).
     * @param request_id The request id to stamp on the row (may be empty).
     * @param caller The session-derived caller (its principal is
     * `console_user`).
     * @param source_ip_hash The pre-computed hashed peer (empty when none).
     * @return `true` when the body may be returned — the audit sink is null (no
     * auditing), the job is not yet terminal (no row owed), the row was already
     * written by an earlier read, or this call appended it successfully;
     * `false` when the completion/failure row could not be durably recorded
     * this attempt (append failed, or a concurrent reader's append is in
     * flight), so the caller must fail closed (no body).
     */
    [[nodiscard]] bool writeTerminalExportAudit(const std::string& job_id,
                                                const commands::scan_result& record,
                                                const std::string& request_id,
                                                const commands::CallerContext& caller,
                                                const std::string& source_ip_hash) const;

    /**
     * @brief Applies the per-session **read** rate limit for a matched read
     * route (list/object), using the `--admin-list-rate-limit` budget.
     * @param session_id The per-session rate-limit key.
     * @param req The incoming request (for the error envelope).
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param[out] limited Receives the rendered `429` (with `Retry-After`) when
     * the limit is exceeded; untouched otherwise.
     * @return `true` when the request is within budget (continue); `false` when
     * over budget (@p limited is the response to return).
     */
    bool allowRequest(const std::string& session_id,
                      const http::BeastRequest& req,
                      const ServerConfig& config,
                      bool is_tls,
                      http::BeastResponse* limited) const;

    /**
     * @brief Applies the per-session **mutation** rate limit for a matched
     * mutation route, using the separate, smaller `--admin-mutation-rate-limit`
     * budget (T-162).
     * @param session_id The per-session rate-limit key.
     * @param req The incoming request (for the error envelope).
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param[out] limited Receives the rendered `429` (with `Retry-After`) when
     * the mutation budget is exceeded; untouched otherwise.
     * @return `true` when the request is within the mutation budget; `false`
     * when over budget (@p limited is the response to return).
     */
    bool allowMutation(const std::string& session_id,
                       const http::BeastRequest& req,
                       const ServerConfig& config,
                       bool is_tls,
                       http::BeastResponse* limited) const;

    /**
     * @brief Shared fixed-window rate-limit check over one owned limiter.
     * @param limiter The owned limiter to consume from.
     * @param limit The per-window request budget; `0` disables (always allows).
     * @param window_seconds The fixed-window length in seconds.
     * @param session_id The per-session rate-limit key.
     * @param req The incoming request (for the error envelope).
     * @param config Server configuration.
     * @param is_tls `true` on a TLS admin connection.
     * @param[out] limited Receives the rendered `429` with `Retry-After` when
     * over budget; untouched otherwise.
     * @return `true` when within budget; `false` when over budget.
     */
    bool applyRateLimit(IRateLimiter& limiter,
                        std::uint64_t limit,
                        std::uint32_t window_seconds,
                        const std::string& session_id,
                        const http::BeastRequest& req,
                        const ServerConfig& config,
                        bool is_tls,
                        http::BeastResponse* limited) const;

    /**
     * @brief Throws if @p method + @p path is already registered on any route
     * table (list/object/mutation), the duplicate-route registration guard.
     * @param method The candidate route method.
     * @param path The candidate route path.
     * @throws std::invalid_argument on a duplicate method+path.
     */
    void requireUniqueRoute(boost::beast::http::verb method, const std::string& path) const;

    /**
     * @brief Writes at most one bounded, values-free identity read-audit row
     * per
     * `(session, command)` per identity window (Task 05.0, T-174).
     *
     * Reuses the as-built bounded transport-audit mechanism
     * (@ref PersistentAuditSink::recordTransportEventBounded) — not a second
     * audit path. Called on **both** success and `not_authorized` for an
     * identity route; the row carries `console_user`, `transport = "admin"`,
     * `action` (the command name), `target_type`, the surrogate `target_id`
     * (empty for a list), `result`, `source_ip_hash` (the hashed peer, never
     * the raw IP; T-174), and `request_id` — **never** a hash join key, a
     * filter value, or a result body. A no-op when @ref audit_sink_ is null.
     * @param target_type The route's `visitor`/`fingerprint`/`ip` label.
     * @param action The command name (`visitor.list`/`visitor.get`/
     * `visitor.related`/`fingerprint.*`/`ip.*`).
     * @param target_id The surrogate id for get/related; empty for list.
     * @param request_id The propagated request id (never a value).
     * @param session_id The per-session dedup key.
     * @param caller The session caller (its `principal` is the `console_user`).
     * @param source_ip_hash The HMAC of the peer address computed from the
     * identity salt (empty leaves the row's `source_ip_hash` absent); never the
     * raw peer and never the salt.
     * @param ok `true` for a successful read, `false` for a `not_authorized`
     * denial (the only two outcomes audited).
     */
    void recordIdentityRead(const std::string& target_type,
                            const std::string& action,
                            const std::string& target_id,
                            const std::string& request_id,
                            const std::string& session_id,
                            const commands::CallerContext& caller,
                            const std::string& source_ip_hash,
                            bool ok) const;

    ///< The one command registry (admin runtime); co-owned, never null.
    std::shared_ptr<commands::CommandRegistry> registry_;

    ///< Clock used by the owned limiters and to compute the `Retry-After`
    ///< seconds from a rate-limit decision's `reset_at`; co-owned, never null.
    ///< Declared before every limiter that borrows it so it is destroyed after
    ///< them.
    std::shared_ptr<const IClock> clock_;

    ///< Stateless query<->args translator.
    AdminQueryTranslator translator_;

    ///< Registered list routes, matched in registration order.
    std::vector<AdminListRoute> list_routes_;

    ///< Registered single-object routes (exact and `{slug}` template), matched
    ///< in registration order.
    std::vector<AdminObjectRoute> object_routes_;

    ///< Registered mutation routes (`PATCH`/`POST`, exact and `{slug}`
    ///< template), matched in registration order (Task 04.0).
    std::vector<AdminMutationRoute> mutation_routes_;

    ///< Registered export job routes (`POST /exports/{kind}`), matched in
    ///< registration order (Task 08.0 subtask 02). Exact paths only.
    std::vector<AdminJobRoute> job_routes_;

    ///< The admin-transport export-job ownership side table (D3), owned here
    ///< and consulted by @ref runExportResultRoute. Held by `unique_ptr` so
    ///< this endpoints object (which owns a non-movable mutex via the registry)
    ///< stays move-constructible for the router builder. Never null after
    ///< construction.
    std::unique_ptr<ExportJobRegistry> export_jobs_;

    ///< Owned per-session request limiter covering **both** admin read route
    ///< kinds — list routes and single-object routes (security review T-150);
    ///< fixed-window, memory-bounded, internally synchronised.
    std::unique_ptr<IRateLimiter> route_limiter_;

    ///< Owned per-session **mutation** request limiter (T-162), a separate
    ///< bucket from @ref route_limiter_ so a read-heavy page cannot starve an
    ///< operator's write and denied mutations cannot flood `admin_audit_log`;
    ///< fixed-window, memory-bounded, internally synchronised.
    std::unique_ptr<IRateLimiter> mutation_limiter_;

    ///< Per-session admin-read-route request limit (list and object routes)
    ///< within @ref list_rate_window_seconds_; a value of `0` disables the
    ///< throttle. Sourced from `--admin-list-rate-limit` (name retained).
    std::uint64_t list_rate_limit_;

    ///< Length in seconds of the admin-read-route rate-limit fixed window.
    ///< Sourced from `--admin-list-rate-window-seconds` (name retained).
    std::uint32_t list_rate_window_seconds_;

    ///< Per-session admin-mutation-route request limit within
    ///< @ref mutation_rate_window_seconds_; a value of `0` disables the
    ///< mutation throttle. Sourced from `--admin-mutation-rate-limit` (T-162).
    std::uint64_t mutation_rate_limit_;

    ///< Length in seconds of the admin-mutation-route rate-limit fixed window.
    ///< Sourced from `--admin-mutation-rate-window-seconds`.
    std::uint32_t mutation_rate_window_seconds_;

    ///< Owned per-session **identity** request limiter (Task 05.0, T-178): a
    ///< separate, smaller bucket from @ref route_limiter_ for the identity
    ///< explorer routes (`visitor.*`/`fingerprint.*`/`ip.*`), the highest-value
    ///< exfiltration surface. Keyed on the session id; internally synchronised.
    std::unique_ptr<IRateLimiter> identity_limiter_;

    ///< Per-session admin-identity-route request limit within
    ///< @ref identity_rate_window_seconds_; `0` disables. Sourced from
    ///< `--admin-identity-rate-limit`.
    std::uint64_t identity_rate_limit_;

    ///< Length in seconds of the admin-identity-route rate-limit fixed window
    ///< AND the identity read-audit dedup window. Sourced from
    ///< `--admin-identity-rate-window-seconds`.
    std::uint32_t identity_rate_window_seconds_;

    ///< Sink for the bounded `audit.read` audit-of-audit row written by the
    ///< `GET /admin/api/v1/audit-log` route (T-198). Co-owned; may be null (no
    ///< audit-of-audit row is written then). Reached only from the admin
    ///< thread.
    std::shared_ptr<PersistentAuditSink> audit_sink_;

    ///< HMAC salt used to hash the peer address into an identity read-audit /
    ///< audit-of-audit row's `source_ip_hash` (Task 05.0, T-174), via the same
    ///< `analytics::ClientIdHasher` mechanism the transport login/
    ///< `permission_denied` rows use. A secret: never logged; only the derived
    ///< hash is stored. Empty disables the hash (the row carries no
    ///< `source_ip_hash`).
    std::string ip_hash_salt_;
};

}  // namespace admin
}  // namespace url_shortener
