#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"

#include <openssl/crypto.h>

#include "url_shortener/admin/query/admin_filter_parser.hpp"
#include "url_shortener/admin/query/page_request.hpp"
#include "url_shortener/admin/query/page_response.hpp"
#include "url_shortener/admin/query/sort_spec.hpp"
#include "url_shortener/admin/query/time_range.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/analytics/client_id_hasher.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/commands/json_scan.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/http_status.hpp"
#include "url_shortener/core/utils.hpp"
#include "url_shortener/http/command_bridge.hpp"
#include "url_shortener/http/query_params.hpp"
#include "url_shortener/http/request_handlers.hpp"
#include "url_shortener/security/username_grammar.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/identity_id.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"

namespace url_shortener
{
namespace admin
{

namespace bhttp = boost::beast::http;

namespace
{

/**
 * @brief One registered path-token kind: its template name and its per-kind
 * grammar validator applied to the already-decoded, hostile-checked segment
 * (ADR 0004 §7; Task 05.0/07.0 generalization).
 *
 * The shared decode + hostile-segment rejection is identical for every kind; a
 * kind contributes only the final grammar predicate. Adding a kind is a single
 * entry in @ref adminPathTokenKinds, never adapter code.
 */
struct AdminPathTokenKind
{
    ///< The token name as it appears inside a template `{...}` segment
    ///< (e.g. `"slug"`, `"username"`).
    std::string name;

    ///< Validates the decoded, hostile-checked segment for this kind. Returns
    ///< `true` when the value is acceptable. Pure; no store/command access.
    std::function<bool(const std::string&)> grammar;
};

/**
 * @brief The one table of registered path-token kinds (ADR 0004 §7).
 *
 * `{slug}` keeps its exact as-built behaviour (`isValidSlug`). `{username}`
 * (Task 07.0) applies the canonical grammar WITHOUT case-folding (an upper-case
 * segment is rejected) and refuses the reserved routing words. Task 05.0 adds
 * `{id}` here as a single entry:
 * @code
 * {"id", [](const std::string& s) { return storage::isValidIdentityId(s); }},
 * @endcode
 * @return The immutable kind table, valid for the program lifetime.
 */
const std::vector<AdminPathTokenKind>& adminPathTokenKinds()
{
    static const std::vector<AdminPathTokenKind> kinds = {
        {"slug",
         [](const std::string& value)
         { return url_shortener::isValidSlug(value); }},
        {"username",
         [](const std::string& value)
         {
             return !security::isReservedUsername(value)
                 && security::isCanonicalUsername(value);
         }},
        // Task 05.0: the identity surrogate id (`^[0-9a-f]{32}$`). A
        // client-supplied full 64-hex hash fails the length check, so a hash
        // can never be used as an `{id}` path value (T-168/T-170).
        {"id",
         [](const std::string& value)
         { return storage::isValidIdentityId(value); }},
    };
    return kinds;
}

/**
 * @brief Looks up a registered token kind by name.
 * @param name The token-kind name (template `{...}` inner text).
 * @return The matching kind, or `nullptr` when none is registered.
 */
const AdminPathTokenKind* findTokenKind(std::string_view name)
{
    for (const AdminPathTokenKind& kind : adminPathTokenKinds()) {
        if (kind.name == name) {
            return &kind;
        }
    }
    return nullptr;
}

///< Upper bound on the number of query parameters a route accepts, bounding
///< per-request work on hostile input (the whole target is already
///< length-capped at the session layer).
constexpr std::size_t k_max_query_params = 32;

///< The four time-range keys a time-range-enabled route additionally accepts.
const char* const k_time_range_keys[] = {"from", "to", "bucket", "timezone"};

///< The bespoke audit-log read route path (Task 07.0). Handled by
///< @ref AdminCommandEndpoints::runAuditListRoute, not a generic list route,
///< because of its privacy-reduced projection and its audit-of-audit write.
constexpr const char* k_audit_log_path = "/admin/api/v1/audit-log";

///< Path prefix of the bespoke export-result read route
///< (`GET /admin/api/v1/exports/{id}`); the single trailing segment is the job
///< id (Task 08.0 subtask 02).
constexpr const char* k_exports_prefix = "/admin/api/v1/exports/";

/**
 * @brief Whether @p value is a well-formed `JobRunner` job id (`j-<digits>`).
 *
 * The export-result route accepts only this shape; any other trailing segment
 * (e.g. the `analytics`/`url-pairs`/`redirect-events` POST-only path tails) is
 * not a job id, so a `GET /exports/<tail>` on them falls through to the
 * job-route method allowlist (`405`) rather than the bespoke result read. A
 * malformed id can never be in the ownership registry, so it would answer
 * `not_found` anyway; refusing it here keeps the two POST tails answering `405`
 * on `GET`.
 * @param value The decoded trailing path segment.
 * @return `true` when @p value is `j-` followed by one or more ASCII digits.
 */
bool isExportJobId(std::string_view value)
{
    if (value.size() < 3 || value[0] != 'j' || value[1] != '-') {
        return false;
    }
    for (std::size_t i = 2; i < value.size(); ++i) {
        if (value[i] < '0' || value[i] > '9') {
            return false;
        }
    }
    return true;
}

/**
 * @brief Parses the leading `rows` count of a job `result` object for the
 * values-free completion audit (D4).
 *
 * All three export kinds build their result object as `{"rows":<n>,...}` (the
 * admin `build_result_json` and the reused `link.export`), so the count is read
 * deterministically from the very start of the object — never by scanning for a
 * `"rows":` token that an embedded `data`/referrer value could otherwise forge.
 * @param result_raw The raw JSON text of the record's `result` member.
 * @return The non-negative row count when @p result_raw begins with
 * `{"rows":<digits>`; `-1` when it does not (then the audit omits the count).
 */
long long leadingResultRowCount(const std::string& result_raw)
{
    static const std::string prefix = "{\"rows\":";
    if (result_raw.compare(0, prefix.size(), prefix) != 0) {
        return -1;
    }
    std::size_t i = prefix.size();
    long long value = 0;
    bool any = false;
    // Bound the accumulation well under `long long` overflow; a result at the
    // 1 MiB inline cap holds far fewer than 10^15 rows, so the guard never
    // trips on a legitimate body and simply stops reading on a hostile run of
    // digits.
    while (i < result_raw.size() && result_raw[i] >= '0' && result_raw[i] <= '9'
           && value < 1'000'000'000'000'000LL)
    {
        value = value * 10 + (result_raw[i] - '0');
        any = true;
        ++i;
    }
    return any ? value : -1;
}

http::BeastResponse invalid(const http::BeastRequest& req,
                            const ServerConfig& config,
                            bool is_tls,
                            const std::string& message)
{
    return url_shortener::makeApiErrorResponse(
        req, config, is_tls, toUnsigned(bhttp::status::bad_request), "invalid_request", message);
}

http::BeastResponse internal(const http::BeastRequest& req,
                             const ServerConfig& config,
                             bool is_tls)
{
    return url_shortener::makeApiErrorResponse(
        req, config, is_tls, toUnsigned(bhttp::status::internal_server_error), "internal_error", "internal error");
}

/**
 * @brief Splits a request target into its `path` and `query` halves at the
 * first `?`, with neither copied (both are views into the request's target).
 * @param req The incoming request.
 * @return `{path, query}`; `query` is empty when the target has no `?`.
 */
std::pair<std::string_view, std::string_view> splitTarget(
    const http::BeastRequest& req)
{
    std::string_view target(req.target().data(), req.target().size());
    const std::size_t q = target.find('?');
    if (q == std::string_view::npos) {
        return {target, std::string_view {}};
    }
    return {target.substr(0, q), target.substr(q + 1)};
}

/**
 * @brief The set of query-parameter names a list route accepts.
 * @param route The matched route descriptor.
 * @return The per-route accepted-name set; any other name is rejected.
 */
std::unordered_set<std::string> acceptedParams(const AdminListRoute& route)
{
    std::unordered_set<std::string> names = {
        "page", "page_size", "sort_by", "sort_direction"};
    for (const AdminListFilter& filter : route.filters) {
        names.insert(filter.param);
    }
    if (route.accepts_time_range) {
        for (const char* key : k_time_range_keys) {
            names.insert(key);
        }
    }
    return names;
}

/**
 * @brief The set of query-parameter names an object route accepts: its declared
 * filters plus (when enabled) the four time-range keys.
 * @param route The matched object route descriptor.
 * @return The per-route accepted-name set; any other name is rejected.
 */
std::unordered_set<std::string> acceptedParams(const AdminObjectRoute& route)
{
    std::unordered_set<std::string> names;
    for (const AdminObjectFilter& filter : route.filters) {
        names.insert(filter.param);
    }
    if (route.accepts_time_range) {
        for (const char* key : k_time_range_keys) {
            names.insert(key);
        }
    }
    return names;
}

/**
 * @brief Parses, counts and de-duplicates the query parameters, rejecting
 * unknown/duplicate names against @p accepted (shared by both route kinds).
 * @param query The raw query string (split off the target).
 * @param accepted The per-route accepted-name set.
 * @param req The incoming request (for the error envelope).
 * @param config Server configuration.
 * @param is_tls `true` on a TLS admin connection.
 * @param[out] params Receives the parsed parameters on success.
 * @param[out] error Receives the rendered `400` on failure.
 * @return `true` on success; `false` with @p error rendered otherwise.
 */
bool parseAcceptedParams(std::string_view query,
                         const std::unordered_set<std::string>& accepted,
                         const http::BeastRequest& req,
                         const ServerConfig& config,
                         bool is_tls,
                         std::vector<http::query_param>* params,
                         http::BeastResponse* error)
{
    std::string parse_error;
    if (!http::parse_query_string(query, params, &parse_error)) {
        *error = invalid(req, config, is_tls, "malformed query string");
        return false;
    }
    if (params->size() > k_max_query_params) {
        *error = invalid(req, config, is_tls, "too many query parameters");
        return false;
    }
    std::unordered_set<std::string> seen;
    for (const http::query_param& param : *params) {
        if (!seen.insert(param.name).second) {
            *error = invalid(req,
                             config,
                             is_tls,
                             "duplicate query parameter: " + param.name);
            return false;
        }
        if (accepted.count(param.name) == 0) {
            *error = invalid(
                req, config, is_tls, "unknown query parameter: " + param.name);
            return false;
        }
    }
    return true;
}

/**
 * @brief Splits a path into its `/`-delimited segments (the empty leading
 * segment before the first `/` is kept, so `/a/b` -> {"", "a", "b"}).
 * @param path The request or template path.
 * @return The ordered segments; a trailing `/` yields a trailing empty segment.
 */
std::vector<std::string_view> splitSegments(std::string_view path)
{
    std::vector<std::string_view> segments;
    std::size_t start = 0;
    while (true) {
        const std::size_t slash = path.find('/', start);
        if (slash == std::string_view::npos) {
            segments.push_back(path.substr(start));
            break;
        }
        segments.push_back(path.substr(start, slash - start));
        start = slash + 1;
    }
    return segments;
}

/**
 * @brief Whether a template path segment is the single captured parameter token
 * (`{name}`): starts with `{` and ends with `}`.
 * @param segment One `/`-delimited segment of a template path.
 * @return `true` when @p segment is a `{...}` parameter token.
 */
bool isParamSegment(std::string_view segment)
{
    return segment.size() >= 2 && segment.front() == '{'
        && segment.back() == '}';
}

/**
 * @brief Whether a path is a template (contains exactly one `{...}` parameter
 * segment).
 * @param path The route path.
 * @return `true` when @p path has one or more `{...}` segments.
 */
bool isTemplatePath(std::string_view path)
{
    for (std::string_view segment : splitSegments(path)) {
        if (isParamSegment(segment)) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Counts the `{...}` parameter segments in a template path (registration
 * validation: exactly one is required).
 * @param path The route path.
 * @return The number of `{...}` segments.
 */
std::size_t countParamSegments(std::string_view path)
{
    std::size_t count = 0;
    for (std::string_view segment : splitSegments(path)) {
        if (isParamSegment(segment)) {
            ++count;
        }
    }
    return count;
}

/**
 * @brief Structurally matches a request path against a template path and
 * captures the single parameter segment.
 *
 * Segment counts must be equal (a trailing slash therefore does not match a
 * template with no trailing slash); every literal segment must compare equal by
 * exact string; the one `{...}` segment is captured. The captured segment must
 * be **non-empty** for a match (an empty capture — e.g. from a trailing slash
 * in a same-count template — is treated as no match, so the caller falls
 * through to the terminal `404`). No decoding/validation happens here (that is
 * @ref AdminCommandEndpoints::decodeSlugSegment).
 * @param template_path The route's template path (one `{...}` segment).
 * @param request_segments The request path's segments.
 * @param[out] captured Receives the raw (still-encoded) captured segment on a
 * match; untouched otherwise.
 * @return `true` on a structural match with a non-empty capture.
 */
bool matchTemplate(std::string_view template_path,
                   const std::vector<std::string_view>& request_segments,
                   std::string_view* captured,
                   std::string_view* token_name)
{
    const std::vector<std::string_view> template_segments =
        splitSegments(template_path);
    if (template_segments.size() != request_segments.size()) {
        return false;
    }
    std::string_view capture;
    std::string_view kind;
    for (std::size_t i = 0; i < template_segments.size(); ++i) {
        if (isParamSegment(template_segments[i])) {
            capture = request_segments[i];
            // The token kind is the inner text of the `{...}` segment.
            kind =
                template_segments[i].substr(1, template_segments[i].size() - 2);
            continue;
        }
        if (template_segments[i] != request_segments[i]) {
            return false;
        }
    }
    if (capture.empty()) {
        return false;
    }
    *captured = capture;
    *token_name = kind;
    return true;
}

/**
 * @brief Whether a JSON member key is a legal command argument name
 * (`[a-z][a-z0-9_]*`), matching @ref commands::args_builder's name grammar.
 *
 * A body member whose key does not match is rejected `400 invalid_request` (it
 * can never be a declared command arg, so it fails closed exactly like an
 * unknown arg), and never reaches `add_raw` (whose contract forbids a malformed
 * name).
 * @param name The decoded member key.
 * @return `true` when @p name is a legal argument name.
 */
bool isArgName(std::string_view name)
{
    if (name.empty() || name.front() < 'a' || name.front() > 'z') {
        return false;
    }
    for (char c : name) {
        const bool ok =
            (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/**
 * @brief The canonical uppercase method token for an `Allow` header entry.
 * @param method The route method.
 * @return `"GET"`, `"PATCH"`, `"POST"`, etc.; empty for an unmapped verb.
 */
std::string methodToken(bhttp::verb method)
{
    switch (method) {
        case bhttp::verb::get:
            return "GET";
        case bhttp::verb::patch:
            return "PATCH";
        case bhttp::verb::post:
            return "POST";
        case bhttp::verb::put:
            return "PUT";
        case bhttp::verb::delete_:
            return "DELETE";
        default:
            return {};
    }
}

/**
 * @brief Renders a `405 method_not_allowed` response carrying an `Allow` header
 * listing the methods a matched path shape accepts (Task 04.0, T-157).
 * @param req The incoming request (for the error envelope).
 * @param config Server configuration.
 * @param is_tls `true` on a TLS admin connection.
 * @param allowed The method set the matched shape allows (stable order).
 * @return The `405` response with the `Allow` header set.
 */
/**
 * @brief Hashes a peer address into a `source_ip_hash` using the identity salt,
 * reusing the exact `analytics::ClientIdHasher` mechanism the login/
 * `permission_denied` audit rows use (Task 05.0, T-174; never a second scheme).
 * @param peer The TCP peer address, or `std::nullopt`.
 * @param salt The identity HMAC salt; empty skips hashing.
 * @return The HMAC-SHA256 hash of the peer string; empty when @p peer is absent
 * or @p salt is empty (then the audit row carries no `source_ip_hash`). Never
 * the raw peer, never the salt.
 */
std::string hashPeer(const std::optional<boost::asio::ip::address>& peer,
                     const std::string& salt)
{
    if (!peer.has_value() || salt.empty()) {
        return std::string();
    }
    analytics::ClientIdHashConfig cfg;
    cfg.salt = salt;
    return analytics::ClientIdHasher::Hash(peer->to_string(), cfg, nullptr);
}

http::BeastResponse methodNotAllowed(const http::BeastRequest& req,
                                     const ServerConfig& config,
                                     bool is_tls,
                                     const std::set<bhttp::verb>& allowed)
{
    http::BeastResponse response = url_shortener::makeApiErrorResponse(
        req, config, is_tls, toUnsigned(bhttp::status::method_not_allowed), "method_not_allowed", "method not allowed");
    std::string allow;
    for (bhttp::verb method : allowed) {
        const std::string token = methodToken(method);
        if (token.empty()) {
            continue;
        }
        if (!allow.empty()) {
            allow += ", ";
        }
        allow += token;
    }
    if (!allow.empty()) {
        response.set(bhttp::field::allow, allow);
    }
    return response;
}

/**
 * @brief Returns @p clock unchanged, or throws when it is null.
 *
 * Runs inside the member-initializer list so the null check happens before any
 * owned limiter dereferences the clock.
 * @param clock The injected clock handle.
 * @return @p clock, guaranteed non-null.
 * @throws std::invalid_argument when @p clock is null.
 */
std::shared_ptr<const IClock> requireClock(std::shared_ptr<const IClock> clock)
{
    if (!clock) {
        throw std::invalid_argument("AdminCommandEndpoints: clock is null");
    }
    return clock;
}

}  // namespace

AdminCommandEndpoints::AdminCommandEndpoints(
    std::shared_ptr<commands::CommandRegistry> registry,
    const AdminConfig& admin,
    std::shared_ptr<const IClock> clock,
    std::shared_ptr<PersistentAuditSink> audit_sink,
    std::string ip_hash_salt)
    : registry_(std::move(registry))
    , clock_(requireClock(std::move(clock)))
    , route_limiter_(std::make_unique<InMemoryRateLimiter>(*clock_))
    , mutation_limiter_(std::make_unique<InMemoryRateLimiter>(*clock_))
    , list_rate_limit_(admin.admin_list_rate_limit)
    , list_rate_window_seconds_(admin.admin_list_rate_window_seconds)
    , mutation_rate_limit_(admin.admin_mutation_rate_limit)
    , mutation_rate_window_seconds_(admin.admin_mutation_rate_window_seconds)
    , identity_limiter_(std::make_unique<InMemoryRateLimiter>(*clock_))
    , identity_rate_limit_(admin.admin_identity_rate_limit)
    , identity_rate_window_seconds_(admin.admin_identity_rate_window_seconds)
    , audit_sink_(std::move(audit_sink))
    , ip_hash_salt_(std::move(ip_hash_salt))
{
    if (!registry_) {
        throw std::invalid_argument("AdminCommandEndpoints: command registry is null");
    }
    // Owned here (held by unique_ptr so this object stays move-constructible
    // for the router builder); records each export job's owner/permission (D3).
    export_jobs_ = std::make_unique<ExportJobRegistry>();
    // Built-in routes. Task 02.0: the URL-pair list route.
    registerListRoute(urlPairsListRoute());
    // Task 03.0: the single-object analytics overview route.
    registerObjectRoute(analyticsOverviewObjectRoute());
    // Task 04.0: the URL-pair detail (template object) + update (mutation)
    // routes.
    registerObjectRoute(urlPairDetailRoute());
    registerMutationRoute(urlPairUpdateRoute());
    // Task 04.0/02: the per-link analytics routes (enriched list + the five
    // per-link template reads). Exact routes win over templates, so the
    // enriched list `/analytics/links` is registered before the `{slug}` detail
    // template.
    registerListRoute(analyticsLinksListRoute());
    registerObjectRoute(analyticsLinkDetailRoute());
    registerObjectRoute(analyticsLinkTimeseriesRoute());
    registerListRoute(analyticsLinkReferrersRoute());
    registerListRoute(analyticsLinkVisitorsRoute());
    registerListRoute(analyticsLinkEventsRoute());
    // Task 07.0: the console-users surface. The `user.*` commands exist only in
    // the admin runtime's registry; these routes simply name them. The
    // `{username}` token kind is resolved through the shared token-kind table.
    registerListRoute(consoleUsersListRoute());
    registerMutationRoute(consoleUsersCreateRoute());
    registerMutationRoute(consoleUserSetRoleRoute());
    registerMutationRoute(consoleUserResetPasswordRoute());
    registerMutationRoute(consoleUserDisableRoute());
    registerMutationRoute(consoleUserEnableRoute());
    // Task 05.0: the identity explorer (`visitor.*`). These routes belong to
    // the identity rate class (tighter budget + values-free read audit). Exact
    // `/visitor-profiles` wins over the `/{id}` and `/{id}/{relation}`
    // templates.
    registerListRoute(visitorProfilesListRoute());
    registerObjectRoute(visitorProfileDetailRoute());
    for (AdminListRoute& route : visitorProfileRelatedRoutes()) {
        registerListRoute(std::move(route));
    }
    // Task 05.0 subtask 02: the fingerprint and IP explorers. Same identity
    // rate class + `{id}` token + values-free read audit as the visitor routes.
    // Exact
    // `/fingerprints` and `/ips` win over their `/{id}` and `/{id}/{relation}`
    // templates.
    registerListRoute(fingerprintsListRoute());
    registerObjectRoute(fingerprintDetailRoute());
    for (AdminListRoute& route : fingerprintRelatedRoutes()) {
        registerListRoute(std::move(route));
    }
    registerListRoute(ipsListRoute());
    registerObjectRoute(ipDetailRoute());
    for (AdminListRoute& route : ipRelatedRoutes()) {
        registerListRoute(std::move(route));
    }
    // Task 08.0 subtask 02: the export surface. The three `POST /exports/*` job
    // routes submit a `read`/`read->write` job on the one JobRunner and render
    // `202 {id,state}`; the read-only `GET /settings` returns `system.info`
    // (incl. the D5 privacy sub-object) as a plain object route. The bespoke
    // `GET /exports/{id}` result read (D3) is handled directly in dispatch().
    registerJobRoute(exportAnalyticsJobRoute());
    registerJobRoute(exportUrlPairsJobRoute());
    registerJobRoute(exportRedirectEventsJobRoute());
    registerObjectRoute(settingsObjectRoute());
}

void AdminCommandEndpoints::requireUniqueRoute(bhttp::verb method,
                                               const std::string& path) const
{
    for (const AdminListRoute& route : list_routes_) {
        if (route.method == method && route.path == path) {
            throw std::invalid_argument("admin route already registered: "
                                        + path);
        }
    }
    for (const AdminObjectRoute& route : object_routes_) {
        if (route.method == method && route.path == path) {
            throw std::invalid_argument("admin route already registered: "
                                        + path);
        }
    }
    for (const AdminMutationRoute& route : mutation_routes_) {
        if (route.method == method && route.path == path) {
            throw std::invalid_argument("admin route already registered: "
                                        + path);
        }
    }
    for (const AdminJobRoute& route : job_routes_) {
        if (route.method == method && route.path == path) {
            throw std::invalid_argument("admin route already registered: "
                                        + path);
        }
    }
}

namespace
{

/**
 * @brief Validates a (possibly template) route path and its `path_param_arg`.
 *
 * A template path (one containing a `{...}` segment) must contain **exactly
 * one** such segment and a non-empty @p path_param_arg; @p path_param_arg must
 * not collide with any declared filter arg (the path value is authoritative and
 * can never be overridden by a same-named query parameter). An exact path (no
 * `{...}` segment) places no constraint on @p path_param_arg.
 * @param path The route path.
 * @param path_param_arg The command arg the captured segment maps to.
 * @param filter_args The declared filter args (checked for a collision).
 * @throws std::invalid_argument on a malformed template or a collision.
 */
void validateRoutePath(const std::string& path,
                       const std::string& path_param_arg,
                       const std::vector<std::string>& filter_args)
{
    if (!isTemplatePath(path)) {
        return;
    }
    if (countParamSegments(path) != 1) {
        throw std::invalid_argument(
            "admin template route must have exactly one token segment: "
            + path);
    }
    // The single token segment must name a REGISTERED token kind (`{slug}`,
    // `{username}`, ...): a typo or an unknown kind is a composition-time
    // programming error, not a runtime 404.
    for (std::string_view segment : splitSegments(path)) {
        if (isParamSegment(segment)) {
            const std::string_view inner =
                segment.substr(1, segment.size() - 2);
            if (findTokenKind(inner) == nullptr) {
                throw std::invalid_argument(
                    "admin template route has an unknown path-token kind: "
                    + path);
            }
        }
    }
    if (path_param_arg.empty()) {
        throw std::invalid_argument(
            "admin template route has an empty path_param_arg on " + path);
    }
    for (const std::string& arg : filter_args) {
        if (arg == path_param_arg) {
            throw std::invalid_argument(
                "admin template route path_param_arg '" + path_param_arg
                + "' collides with a declared filter arg on " + path);
        }
    }
}

}  // namespace

void AdminCommandEndpoints::registerListRoute(AdminListRoute route)
{
    requireUniqueRoute(route.method, route.path);
    std::unordered_set<std::string> params;
    std::vector<std::string> filter_args;
    for (const AdminListFilter& filter : route.filters) {
        if (filter.arg.empty()) {
            throw std::invalid_argument("admin list filter has empty arg on "
                                        + route.path);
        }
        // A list route forwards filters through the shared AdminFilter parser /
        // adminFilterValue (unlike object routes, which read the raw query
        // value). A declared filter whose param the parser cannot supply would
        // be silently dropped at request time (the translator's
        // adminFilterValue returns nullptr), so fail fast here instead: every
        // list filter param MUST be a recognized AdminFilter vocabulary name
        // (D1 "impossible by construction").
        const std::vector<std::string>& vocab = adminFilterNames();
        if (std::find(vocab.begin(), vocab.end(), filter.param) == vocab.end())
        {
            throw std::invalid_argument(
                "admin list route declares filter param '" + filter.param
                + "' with no AdminFilter parser support on " + route.path);
        }
        if (!params.insert(filter.param).second) {
            throw std::invalid_argument("admin list route has duplicate param '"
                                        + filter.param + "' on " + route.path);
        }
        filter_args.push_back(filter.arg);
    }
    if (route.accepts_time_range
        && (route.from_arg.empty() || route.to_arg.empty()
            || route.bucket_arg.empty() || route.timezone_arg.empty()))
    {
        throw std::invalid_argument(
            "admin list route has a time range but an empty time-range arg on "
            + route.path);
    }
    validateRoutePath(route.path, route.path_param_arg, filter_args);
    list_routes_.push_back(std::move(route));
}

void AdminCommandEndpoints::registerObjectRoute(AdminObjectRoute route)
{
    requireUniqueRoute(route.method, route.path);
    std::unordered_set<std::string> params;
    std::vector<std::string> filter_args;
    for (const AdminObjectFilter& filter : route.filters) {
        if (filter.arg.empty()) {
            throw std::invalid_argument("admin object filter has empty arg on "
                                        + route.path);
        }
        if (!params.insert(filter.param).second) {
            throw std::invalid_argument(
                "admin object route has duplicate param '" + filter.param
                + "' on " + route.path);
        }
        filter_args.push_back(filter.arg);
    }
    if (route.accepts_time_range
        && (route.from_arg.empty() || route.to_arg.empty()
            || route.bucket_arg.empty()))
    {
        throw std::invalid_argument(
            "admin object route has a time range but an empty time-range arg "
            "on "
            + route.path);
    }
    validateRoutePath(route.path, route.path_param_arg, filter_args);
    object_routes_.push_back(std::move(route));
}

void AdminCommandEndpoints::registerMutationRoute(AdminMutationRoute route)
{
    if (route.method != bhttp::verb::patch && route.method != bhttp::verb::post)
    {
        throw std::invalid_argument(
            "admin mutation route method must be PATCH or POST: " + route.path);
    }
    if (route.command.empty()) {
        throw std::invalid_argument("admin mutation route has empty command on "
                                    + route.path);
    }
    if (route.max_body_bytes == 0) {
        throw std::invalid_argument(
            "admin mutation route has a zero max_body_bytes on " + route.path);
    }
    requireUniqueRoute(route.method, route.path);
    // A mutation route accepts no query filters, so there is no filter-arg set
    // to collide with the path parameter.
    validateRoutePath(route.path, route.path_param_arg, {});
    mutation_routes_.push_back(std::move(route));
}

void AdminCommandEndpoints::registerJobRoute(AdminJobRoute route)
{
    if (route.method != bhttp::verb::post) {
        throw std::invalid_argument("admin job route method must be POST: "
                                    + route.path);
    }
    if (route.command.empty()) {
        throw std::invalid_argument("admin job route has empty command on "
                                    + route.path);
    }
    if (route.max_body_bytes == 0) {
        throw std::invalid_argument(
            "admin job route has a zero max_body_bytes on " + route.path);
    }
    if (isTemplatePath(route.path)) {
        throw std::invalid_argument(
            "admin job route path must be exact (no token): " + route.path);
    }
    requireUniqueRoute(route.method, route.path);
    job_routes_.push_back(std::move(route));
}

std::optional<http::BeastResponse> AdminCommandEndpoints::dispatch(
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const commands::CallerContext& caller,
    const std::string& session_id,
    const std::optional<boost::asio::ip::address>& peer) const
{
    const std::string_view path = splitTarget(req).first;
    const bhttp::verb method = req.method();

    // Hash the peer ONCE per request for any identity read-audit /
    // audit-of-audit row this dispatch may write (T-174). Empty when there is
    // no peer or no identity salt; the raw peer is never stored and never
    // leaves this scope.
    const std::string source_ip_hash = hashPeer(peer, ip_hash_salt_);

    // The method allowlist for every registered shape (exact or template) whose
    // path matches the request path, so a known-path/wrong-method request is
    // uniformly `405 + Allow` (Task 04.0/02 ruling c) — exact paths included,
    // not only templates. An unregistered path stays a `404` (shape_matched is
    // false -> std::nullopt, the router terminal).
    std::set<bhttp::verb> allowed_methods;
    bool shape_matched = false;

    // 0. Task 07.0: the bespoke audit-log read route. Handled before the
    // generic
    //    tables because it needs a privacy-reduced projection and a mandatory
    //    audit-of-audit write; a wrong method on this exact path is a uniform
    //    `405 + Allow: GET` like every other known shape.
    if (path == k_audit_log_path) {
        shape_matched = true;
        allowed_methods.insert(bhttp::verb::get);
        if (method == bhttp::verb::get) {
            return runAuditListRoute(
                req, config, is_tls, caller, session_id, source_ip_hash);
        }
    }

    // 0b. Task 08.0: the bespoke export-result read (`GET /exports/{id}`) with
    //     the D3 ownership/permission re-check. Only a well-formed job id as
    //     the single trailing segment is handled here; a `GET` on the POST-only
    //     export paths (`/exports/analytics` etc.) is not a job id, so it falls
    //     through to the job-route method allowlist below (uniform `405 +
    //     Allow`).
    if (method == bhttp::verb::get
        && path.substr(0, std::string_view(k_exports_prefix).size())
            == k_exports_prefix)
    {
        const std::string_view tail =
            path.substr(std::string_view(k_exports_prefix).size());
        if (!tail.empty() && tail.find('/') == std::string_view::npos
            && isExportJobId(tail))
        {
            return runExportResultRoute(std::string(tail),
                                        req,
                                        config,
                                        is_tls,
                                        caller,
                                        session_id,
                                        source_ip_hash);
        }
    }

    // 1. Exact (non-template) routes take precedence over template routes
    //    (ADR 0004 §7, T-157). So the `/url-pairs` list route always wins over
    //    the `/url-pairs/{slug}` detail/update templates. A path match with the
    //    wrong method contributes to the 405 allowlist instead of falling
    //    through to a 404.
    for (const AdminListRoute& route : list_routes_) {
        if (isTemplatePath(route.path) || path != route.path) {
            continue;
        }
        shape_matched = true;
        allowed_methods.insert(route.method);
        if (method == route.method) {
            return runListRoute(route,
                                req,
                                config,
                                is_tls,
                                caller,
                                session_id,
                                nullptr,
                                source_ip_hash);
        }
    }
    for (const AdminObjectRoute& route : object_routes_) {
        if (isTemplatePath(route.path) || path != route.path) {
            continue;
        }
        shape_matched = true;
        allowed_methods.insert(route.method);
        if (method == route.method) {
            return runObjectRoute(route,
                                  req,
                                  config,
                                  is_tls,
                                  caller,
                                  session_id,
                                  nullptr,
                                  source_ip_hash);
        }
    }
    for (const AdminMutationRoute& route : mutation_routes_) {
        if (isTemplatePath(route.path) || path != route.path) {
            continue;
        }
        shape_matched = true;
        allowed_methods.insert(route.method);
        if (method == route.method) {
            return runMutationRoute(
                route, req, config, is_tls, caller, session_id, nullptr);
        }
    }
    for (const AdminJobRoute& route : job_routes_) {
        if (path != route.path) {
            continue;
        }
        shape_matched = true;
        allowed_methods.insert(route.method);
        if (method == route.method) {
            return runJobRoute(
                route, req, config, is_tls, caller, session_id, source_ip_hash);
        }
    }

    // 2. Template routes, matched segment-wise. Collect the method allowlist
    // for
    //    every template shape that structurally matches the request path so a
    //    known-shape/wrong-method request is `405 + Allow`; a method that
    //    matches runs after the single slug decode (`400` on a hostile slug,
    //    before any command).
    const std::vector<std::string_view> request_segments = splitSegments(path);
    std::string_view captured;
    std::string_view token_name;

    for (const AdminListRoute& route : list_routes_) {
        if (!isTemplatePath(route.path)
            || !matchTemplate(
                route.path, request_segments, &captured, &token_name))
        {
            continue;
        }
        shape_matched = true;
        allowed_methods.insert(route.method);
        if (method == route.method) {
            std::string value;
            if (!decodeTokenSegment(token_name, captured, &value)) {
                return invalid(
                    req, config, is_tls, "invalid " + std::string(token_name));
            }
            const PathCapture capture {route.path_param_arg, value};
            return runListRoute(route,
                                req,
                                config,
                                is_tls,
                                caller,
                                session_id,
                                &capture,
                                source_ip_hash);
        }
    }
    for (const AdminObjectRoute& route : object_routes_) {
        if (!isTemplatePath(route.path)
            || !matchTemplate(
                route.path, request_segments, &captured, &token_name))
        {
            continue;
        }
        shape_matched = true;
        allowed_methods.insert(route.method);
        if (method == route.method) {
            std::string value;
            if (!decodeTokenSegment(token_name, captured, &value)) {
                return invalid(
                    req, config, is_tls, "invalid " + std::string(token_name));
            }
            const PathCapture capture {route.path_param_arg, value};
            return runObjectRoute(route,
                                  req,
                                  config,
                                  is_tls,
                                  caller,
                                  session_id,
                                  &capture,
                                  source_ip_hash);
        }
    }
    for (const AdminMutationRoute& route : mutation_routes_) {
        if (!isTemplatePath(route.path)
            || !matchTemplate(
                route.path, request_segments, &captured, &token_name))
        {
            continue;
        }
        shape_matched = true;
        allowed_methods.insert(route.method);
        if (method == route.method) {
            std::string value;
            if (!decodeTokenSegment(token_name, captured, &value)) {
                return invalid(
                    req, config, is_tls, "invalid " + std::string(token_name));
            }
            const PathCapture capture {route.path_param_arg, value};
            return runMutationRoute(
                route, req, config, is_tls, caller, session_id, &capture);
        }
    }

    // 3. A known path shape with a disallowed method is `405 + Allow`; a path
    //    matching no shape falls through to the router terminal `404`.
    if (shape_matched) {
        return methodNotAllowed(req, config, is_tls, allowed_methods);
    }
    return std::nullopt;
}

bool AdminCommandEndpoints::applyRateLimit(IRateLimiter& limiter,
                                           std::uint64_t limit,
                                           std::uint32_t window_seconds,
                                           const std::string& session_id,
                                           const http::BeastRequest& req,
                                           const ServerConfig& config,
                                           bool is_tls,
                                           http::BeastResponse* limited) const
{
    // Per-session rate limit, applied after authentication and before any
    // parsing or command work. Keyed on the session id so one abusive session
    // cannot starve others, and so the shared loopback peer address is never
    // the key. A limit of 0 disables it.
    if (limit == 0) {
        return true;
    }
    const RateLimitDecision decision =
        limiter.Allow(session_id, limit, std::chrono::seconds(window_seconds));
    if (decision.allowed) {
        return true;
    }
    http::BeastResponse response = url_shortener::makeApiErrorResponse(
        req, config, is_tls, toUnsigned(bhttp::status::too_many_requests), "rate_limited", "too many requests");
    // Retry-After: whole seconds until the fixed window resets, from the
    // decision's reset_at (never below 1 while the window is still open).
    long long retry = std::chrono::duration_cast<std::chrono::seconds>(
                          decision.reset_at - clock_->now())
                          .count();
    if (retry < 1) {
        retry = 1;
    }
    response.set(bhttp::field::retry_after, std::to_string(retry));
    *limited = std::move(response);
    return false;
}

bool AdminCommandEndpoints::allowRequest(const std::string& session_id,
                                         const http::BeastRequest& req,
                                         const ServerConfig& config,
                                         bool is_tls,
                                         http::BeastResponse* limited) const
{
    // Admin read-route budget (security review T-150).
    return applyRateLimit(*route_limiter_,
                          list_rate_limit_,
                          list_rate_window_seconds_,
                          session_id,
                          req,
                          config,
                          is_tls,
                          limited);
}

bool AdminCommandEndpoints::allowMutation(const std::string& session_id,
                                          const http::BeastRequest& req,
                                          const ServerConfig& config,
                                          bool is_tls,
                                          http::BeastResponse* limited) const
{
    // Separate, smaller mutation budget (T-162): keeps a read-heavy page from
    // starving an operator's write, and bounds `admin_audit_log` growth from a
    // flood of denied mutations.
    return applyRateLimit(*mutation_limiter_,
                          mutation_rate_limit_,
                          mutation_rate_window_seconds_,
                          session_id,
                          req,
                          config,
                          is_tls,
                          limited);
}

http::BeastResponse AdminCommandEndpoints::runListRoute(
    const AdminListRoute& route,
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const commands::CallerContext& caller,
    const std::string& session_id,
    const PathCapture* capture,
    const std::string& source_ip_hash) const
{
    // 0. Per-session rate limit (with Retry-After on 429). Identity routes use
    //    the tighter identity budget (T-178); all other reads use the shared
    //    read budget.
    http::BeastResponse limited;
    const bool within = route.identity
        ? applyRateLimit(*identity_limiter_,
                         identity_rate_limit_,
                         identity_rate_window_seconds_,
                         session_id,
                         req,
                         config,
                         is_tls,
                         &limited)
        : allowRequest(session_id, req, config, is_tls, &limited);
    if (!within) {
        return limited;
    }

    // 1. Parse + validate the accepted parameters (strict, per route).
    const std::string_view query = splitTarget(req).second;
    std::vector<http::query_param> params;
    http::BeastResponse error;
    if (!parseAcceptedParams(
            query, acceptedParams(route), req, config, is_tls, &params, &error))
    {
        return error;
    }

    // 2. Parse the filter, page request, and (when enabled) the time range.
    AdminFilter filter;
    if (!AdminFilter::parse(params, req, config, is_tls, &filter, &error)) {
        return error;
    }
    PageRequest page;
    if (!PageRequest::parse(params, req, config, is_tls, &page, &error)) {
        return error;
    }
    TimeRange time_range;
    if (route.accepts_time_range
        && !TimeRange::parse(params, req, config, is_tls, &time_range, &error))
    {
        return error;
    }

    // 3. Translate into the command args (no per-command logic here).
    commands::args_builder args;
    if (!translator_.toListArgs(route,
                                page,
                                filter,
                                time_range,
                                req,
                                config,
                                is_tls,
                                &args,
                                &error))
    {
        return error;
    }

    // 3b. Inject the captured, validated template path parameter (e.g. `slug`)
    // as a command arg. Registration guarantees it does not collide with a
    // declared filter arg, and an unknown query parameter of the same name was
    // already rejected above, so the path value is authoritative.
    if (capture != nullptr) {
        args.add_string(capture->arg, capture->value);
    }

    // 3c. Inject the route's constant command arguments (e.g. the `relation`
    // discriminator wired per declared `visitor.related` route). A constant
    // never collides with a query parameter (those are rejected as unknown
    // above).
    for (const auto& constant : route.constant_args) {
        args.add_raw(constant.first, constant.second);
    }

    // 4. Execute as the session-derived caller.
    commands::CommandRequest request;
    request.v = 1;
    request.id = requestIdFromRequest(req);
    request.command = route.command;
    request.args_json = args.str();
    const commands::CommandResponse response =
        registry_->execute(caller, request);

    // 4b. Identity read audit (T-174): a success or `not_authorized`-denied
    // read writes at most one bounded, values-free row per (session, command)
    // window.
    if (route.identity) {
        const std::string target_id =
            capture != nullptr ? capture->value : std::string();
        const bool denied = !response.ok
            && response.error.code
                == commands::CommandErrorCode::not_authorized;
        if (response.ok || denied) {
            recordIdentityRead(route.identity_target_type,
                               route.command,
                               target_id,
                               request.id,
                               session_id,
                               caller,
                               source_ip_hash,
                               response.ok);
        }
    }

    // 5. Render. A failure maps through the as-built error-code -> HTTP table;
    // a success is reshaped into the admin PageResponse envelope.
    if (!response.ok) {
        const commands::error_info& info =
            commands::error_info_for(response.error.code);
        return url_shortener::makeApiErrorResponse(
            req,
            config,
            is_tls,
            info.legacy_rest_status,
            http::legacy_error_code(response.error),
            response.error.message);
    }
    if (response.job.has_value()) {
        return internal(req, config, is_tls);
    }

    bool ok = false;
    PageResponse out = translator_.fromListResult(response.result_json, &ok);
    if (!ok) {
        return internal(req, config, is_tls);
    }
    out.page = page.page;
    out.page_size = page.page_size;
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(bhttp::status::ok), out.serialize(), "application/json");
}

http::BeastResponse AdminCommandEndpoints::runObjectRoute(
    const AdminObjectRoute& route,
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const commands::CallerContext& caller,
    const std::string& session_id,
    const PathCapture* capture,
    const std::string& source_ip_hash) const
{
    // 0. Per-session rate limit (with Retry-After on 429). Identity object
    // routes
    //    use the tighter identity budget (T-178).
    http::BeastResponse limited;
    const bool within = route.identity
        ? applyRateLimit(*identity_limiter_,
                         identity_rate_limit_,
                         identity_rate_window_seconds_,
                         session_id,
                         req,
                         config,
                         is_tls,
                         &limited)
        : allowRequest(session_id, req, config, is_tls, &limited);
    if (!within) {
        return limited;
    }

    // 1. Parse + validate the accepted parameters (strict, per route).
    const std::string_view query = splitTarget(req).second;
    std::vector<http::query_param> params;
    http::BeastResponse error;
    if (!parseAcceptedParams(
            query, acceptedParams(route), req, config, is_tls, &params, &error))
    {
        return error;
    }

    // 2. Parse the time range (validates from/to/bucket/timezone; 400 on a bad
    // bucket such as `minute`, an inverted or over-366-day range, or a
    // malformed timezone). Index the params for the declared-filter lookups.
    TimeRange time_range;
    if (route.accepts_time_range
        && !TimeRange::parse(params, req, config, is_tls, &time_range, &error))
    {
        return error;
    }
    std::unordered_map<std::string, std::string> by_name;
    by_name.reserve(params.size());
    for (const http::query_param& param : params) {
        by_name.emplace(param.name, param.value);
    }

    // 3. Build the command args from the route descriptor alone (no per-command
    // logic, contract C1): each declared filter present is forwarded under its
    // mapped arg (value re-validated as bounded free text, no control bytes),
    // and from/to/bucket are forwarded under the mapped arg names. `timezone`
    // is validated but never forwarded (bucketing stays UTC this milestone).
    commands::args_builder args;
    for (const AdminObjectFilter& filter : route.filters) {
        const auto it = by_name.find(filter.param);
        if (it == by_name.end()) {
            continue;
        }
        if (!isFreeTextValue(it->second)) {
            return invalid(req,
                           config,
                           is_tls,
                           "invalid value for parameter: " + filter.param);
        }
        args.add_string(filter.arg, it->second);
    }
    if (route.accepts_time_range) {
        if (time_range.present) {
            args.add_int(route.from_arg, time_range.from);
            args.add_int(route.to_arg, time_range.to);
        }
        if (!time_range.bucket.empty()) {
            args.add_string(route.bucket_arg, time_range.bucket);
        }
    }

    // 3b. Inject the captured, validated template path parameter (e.g. `slug`).
    // Registration guarantees no collision with a declared filter arg, so the
    // path value is authoritative and cannot be overridden by a query param.
    if (capture != nullptr) {
        args.add_string(capture->arg, capture->value);
    }

    // 4. Execute as the session-derived caller (authorization happens inside
    // execute, contract C7; the admin transport applies no REST refusal).
    commands::CommandRequest request;
    request.v = 1;
    request.id = requestIdFromRequest(req);
    request.command = route.command;
    request.args_json = args.str();
    const commands::CommandResponse response =
        registry_->execute(caller, request);

    // 4b. Identity read audit (T-174), for an identity object route (e.g.
    // `visitor.get`): success or `not_authorized` writes one bounded,
    // values-free row carrying the surrogate target id (never a hash/body).
    if (route.identity) {
        const std::string target_id =
            capture != nullptr ? capture->value : std::string();
        const bool denied = !response.ok
            && response.error.code
                == commands::CommandErrorCode::not_authorized;
        if (response.ok || denied) {
            recordIdentityRead(route.identity_target_type,
                               route.command,
                               target_id,
                               request.id,
                               session_id,
                               caller,
                               source_ip_hash,
                               response.ok);
        }
    }

    // 5. Render. A failure maps through the as-built error-code -> HTTP table.
    // A success returns the command's result object verbatim, after validating
    // it is a well-formed JSON object (an object route never returns a job, and
    // a non-object body is a handler programming error -> 500).
    if (!response.ok) {
        const commands::error_info& info =
            commands::error_info_for(response.error.code);
        return url_shortener::makeApiErrorResponse(
            req,
            config,
            is_tls,
            info.legacy_rest_status,
            http::legacy_error_code(response.error),
            response.error.message);
    }
    if (response.job.has_value()) {
        return internal(req, config, is_tls);
    }
    const commands::scan_result scanned = commands::scan_object(
        response.result_json, commands::k_result_scan_limits);
    if (!scanned.ok) {
        return internal(req, config, is_tls);
    }
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(bhttp::status::ok), response.result_json, "application/json");
}

namespace
{

/**
 * @brief Performs the KIND-INDEPENDENT part of a path-token decode: the
 * decode-length bound, the single percent-decode, and the hostile-byte /
 * dot-segment rejection shared by every token kind (ADR 0004 §7).
 *
 * This is byte-for-byte the pre-grammar behaviour of the as-built `{slug}`
 * decode, factored out so every kind (`{slug}`, `{username}`, Task 05.0 `{id}`)
 * shares it and only the final grammar predicate differs.
 * @param raw The captured, still-encoded path segment.
 * @param[out] decoded Receives the decoded value on success; untouched on
 * failure.
 * @return `true` when @p raw decodes cleanly and survives the shared hostile /
 * dot-segment checks; `false` otherwise.
 */
bool decodeHostileSegment(std::string_view raw, std::string* decoded)
{
    // Guard the raw length before decoding: a token is at most 64 bytes, and a
    // single percent-decode can only shrink it, so anything well past that is
    // hostile. This bounds per-request work and pre-empts a 65-byte segment.
    constexpr std::size_t k_max_raw_segment = 192;
    if (raw.empty() || raw.size() > k_max_raw_segment) {
        return false;
    }

    // Reject forbidden bytes present BEFORE the decode (a literal separator,
    // NUL or control byte in the segment).
    for (char c : raw) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (c == '/' || c == '\\' || byte == 0 || std::iscntrl(byte)) {
            return false;
        }
    }

    // Percent-decode exactly once. A `%` must be followed by two hex digits,
    // else the segment is malformed and rejected (never a decode-twice).
    const auto hex_value = [](unsigned char c) -> int
    {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    std::string value;
    value.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != '%') {
            value.push_back(raw[i]);
            continue;
        }
        if (i + 2 >= raw.size()) {
            return false;
        }
        const int hi = hex_value(static_cast<unsigned char>(raw[i + 1]));
        const int lo = hex_value(static_cast<unsigned char>(raw[i + 2]));
        if (hi < 0 || lo < 0) {
            return false;
        }
        value.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
    }

    // Reject forbidden bytes AFTER the decode: an encoded separator
    // (`%2f`->`/`,
    // `%5c`->`\`), an encoded `%` (`%25`->`%`, a surviving/double-encoded
    // separator vector), NUL (`%00`), or any control byte.
    for (char c : value) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (c == '/' || c == '\\' || c == '%' || byte == 0
            || std::iscntrl(byte))
        {
            return false;
        }
    }

    // Dot-segments are rejected for every kind (reserved words are a per-kind
    // grammar concern, handled by the kind's validator).
    if (value == "." || value == "..") {
        return false;
    }
    *decoded = std::move(value);
    return true;
}

}  // namespace

bool AdminCommandEndpoints::decodeTokenSegment(std::string_view kind,
                                               std::string_view raw,
                                               std::string* out)
{
    const AdminPathTokenKind* token = findTokenKind(kind);
    if (token == nullptr) {
        return false;  // unknown kind: fail closed (never a store probe)
    }
    std::string decoded;
    if (!decodeHostileSegment(raw, &decoded)) {
        return false;
    }
    // Per-kind grammar. For `{username}` this is the canonical lower-case
    // grammar WITHOUT folding (an upper-case segment fails) plus the reserved
    // word refusal; for `{slug}` it is `isValidSlug`. Reserved slugs are not
    // special-cased (a valid reserved slug reaches the command, which returns
    // `not_found`).
    if (!token->grammar(decoded)) {
        return false;
    }
    *out = std::move(decoded);
    return true;
}

bool AdminCommandEndpoints::decodeSlugSegment(std::string_view raw,
                                              std::string* out)
{
    // The `{slug}` kind: byte-for-byte the as-built behaviour (all existing
    // template tests stay green); now expressed through the shared mechanism.
    return decodeTokenSegment("slug", raw, out);
}

http::BeastResponse AdminCommandEndpoints::runMutationRoute(
    const AdminMutationRoute& route,
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const commands::CallerContext& caller,
    const std::string& session_id,
    const PathCapture* capture) const
{
    // 0. Per-session MUTATION rate limit (separate, smaller budget; T-162),
    // applied after authentication/CSRF (done by the middleware) and BEFORE any
    // body parse or command dispatch, so an over-budget request runs no command
    // and writes no audit row of its own.
    http::BeastResponse limited;
    if (!allowMutation(session_id, req, config, is_tls, &limited)) {
        return limited;
    }

    // 1. No query parameters are accepted on a mutation route (none declared).
    const std::string_view query = splitTarget(req).second;
    if (!query.empty()) {
        return invalid(req,
                       config,
                       is_tls,
                       "query parameters are not accepted on this route");
    }

    // 2. Body-size cap enforced BEFORE parsing (small, well under the args
    // scanner's outer bound). A larger body never reaches the scanner.
    if (req.body().size() > route.max_body_bytes) {
        return invalid(req, config, is_tls, "request body too large");
    }

    // 3. The body must be a JSON object, parsed with the sanctioned scanner
    // (which rejects duplicate members, NUL-in-key, and a non-object top
    // level).
    commands::scan_limits limits;
    limits.max_bytes = route.max_body_bytes;
    limits.max_depth = 8;
    limits.max_members = 64;
    // Non-const so a secret body value (e.g. a password) in a scanned member
    // can be zeroised after `execute` returns (T-188): this adapter owns the
    // scanned copies.
    commands::scan_result body = commands::scan_object(req.body(), limits);
    if (!body.ok) {
        return invalid(
            req, config, is_tls, "request body must be a JSON object");
    }

    // 4. Build the command args: the authoritative path parameter first, then
    // every body member forwarded VERBATIM (the command's ArgSpec rejects any
    // it does not declare; the transport never drops or renames a field,
    // T-164). A body member that would override the path parameter, or whose
    // key is not a legal argument name, is rejected `400 invalid_request`.
    commands::args_builder args;
    if (capture != nullptr) {
        args.add_string(capture->arg, capture->value);
    }
    for (const commands::json_member& member : body.members) {
        if (capture != nullptr && member.key == capture->arg) {
            return invalid(
                req, config, is_tls, "body cannot override the path parameter");
        }
        if (member.key == route.path_param_arg) {
            return invalid(
                req, config, is_tls, "body cannot override the path parameter");
        }
        if (!isArgName(member.key)) {
            return invalid(req, config, is_tls, "invalid field name");
        }
        args.add_raw(member.key, member.raw);
    }

    // 5. Execute as the session-derived caller. Authorization is the registry's
    // (`link.update` is `Permission::write`, so a read-only session is refused
    // `not_authorized` with no side effect); the registry emits exactly one
    // audit row for this attempt (success or denial) with no argument values.
    commands::CommandRequest request;
    request.v = 1;
    request.id = requestIdFromRequest(req);
    request.command = route.command;
    request.args_json = args.str();
    const commands::CommandResponse response =
        registry_->execute(caller, request);

    // 5b. Zeroise the adapter-owned buffers that may carry a secret argument
    // VALUE (e.g. a `password` body member): the `args_json` string this
    // adapter built and the scanned body members (T-188). `execute` received
    // `request` by `const&` and so could not scrub it; the registry's own
    // `ArgsView` already scrubbed its copy. The transport-owned `req.body()` is
    // never logged (the admin middleware does not log request bodies).
    if (!request.args_json.empty()) {
        OPENSSL_cleanse(&request.args_json[0], request.args_json.size());
    }
    for (commands::json_member& member : body.members) {
        if (!member.raw.empty()) {
            OPENSSL_cleanse(&member.raw[0], member.raw.size());
        }
    }

    // 6. Render. A failure maps through the as-built error-code -> HTTP table;
    // a success returns the command's result object (the updated link view)
    // verbatim after validating it is a JSON object. `Cache-Control: no-store`
    // and the admin security headers are applied by the router choke point.
    if (!response.ok) {
        const commands::error_info& info =
            commands::error_info_for(response.error.code);
        return url_shortener::makeApiErrorResponse(
            req,
            config,
            is_tls,
            info.legacy_rest_status,
            http::legacy_error_code(response.error),
            response.error.message);
    }
    if (response.job.has_value()) {
        return internal(req, config, is_tls);
    }
    const commands::scan_result scanned = commands::scan_object(
        response.result_json, commands::k_result_scan_limits);
    if (!scanned.ok) {
        return internal(req, config, is_tls);
    }
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(bhttp::status::ok), response.result_json, "application/json");
}

namespace
{

///< The exact-match string filters the audit-log route accepts; each maps
///< one-to-one to the identically-named `audit.list` command arg.
const char* const k_audit_filter_params[] = {
    "user", "action", "result", "target_type", "target_id"};

/**
 * @brief Parses a bounded UTC-epoch-seconds parameter value (`from`/`to`).
 * @param value The raw parameter value.
 * @param[out] out Receives the parsed epoch on success.
 * @return `true` when @p value is 1..10 ASCII digits and within the epoch cap;
 * `false` otherwise.
 */
bool parseEpochParam(const std::string& value, long long* out)
{
    if (value.empty() || value.size() > 10) {
        return false;
    }
    long long parsed = 0;
    for (char c : value) {
        if (c < '0' || c > '9') {
            return false;
        }
        parsed = parsed * 10 + (c - '0');
    }
    if (parsed > k_admin_max_epoch_seconds) {
        return false;
    }
    *out = parsed;
    return true;
}

}  // namespace

http::BeastResponse AdminCommandEndpoints::runAuditListRoute(
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const commands::CallerContext& caller,
    const std::string& session_id,
    const std::string& source_ip_hash) const
{
    // 0. Per-session read rate limit (shared budget; Retry-After on 429).
    http::BeastResponse limited;
    if (!allowRequest(session_id, req, config, is_tls, &limited)) {
        return limited;
    }

    // 1. Accept EXACTLY the declared parameters: paging, from/to, and the five
    //    exact-match filters. Anything else (including `sort_by`) is rejected.
    std::unordered_set<std::string> accepted = {
        "page", "page_size", "sort_by", "sort_direction", "from", "to"};
    for (const char* name : k_audit_filter_params) {
        accepted.insert(name);
    }
    const std::string_view query = splitTarget(req).second;
    std::vector<http::query_param> params;
    http::BeastResponse error;
    if (!parseAcceptedParams(
            query, accepted, req, config, is_tls, &params, &error))
    {
        return error;
    }

    // 2. Paging. `sort_by` is an accepted NAME (so an unknown-parameter 400 is
    //    not misleading) but no sort field is allowed: any supplied sort is
    //    `400 invalid_request` (fixed newest-first ordering, ruling 6).
    PageRequest page;
    if (!PageRequest::parse(params, req, config, is_tls, &page, &error)) {
        return error;
    }
    if (page.sort.present) {
        return invalid(req, config, is_tls, "invalid sort_by");
    }

    // 3. from/to (independent, each capped at 4,000,000,000; both-present ->
    //    from<=to and span<=366 days). Index the params for lookup.
    std::unordered_map<std::string, std::string> by_name;
    by_name.reserve(params.size());
    for (const http::query_param& param : params) {
        by_name.emplace(param.name, param.value);
    }
    bool have_from = false;
    bool have_to = false;
    long long from_val = 0;
    long long to_val = 0;
    if (const auto it = by_name.find("from"); it != by_name.end()) {
        if (!parseEpochParam(it->second, &from_val)) {
            return invalid(
                req, config, is_tls, "invalid value for parameter: from");
        }
        have_from = true;
    }
    if (const auto it = by_name.find("to"); it != by_name.end()) {
        if (!parseEpochParam(it->second, &to_val)) {
            return invalid(
                req, config, is_tls, "invalid value for parameter: to");
        }
        have_to = true;
    }
    if (have_from && have_to) {
        if (from_val > to_val) {
            return invalid(req, config, is_tls, "from must not be after to");
        }
        if (to_val - from_val > k_admin_max_range_seconds) {
            return invalid(req, config, is_tls, "range exceeds 366 days");
        }
    }

    // 4. Build the command args: offset/limit from paging (overflow-guarded),
    //    from/to as integers, and each supplied exact-match filter forwarded as
    //    bounded, control-free text (the five map one-to-one to command args).
    constexpr long long k_offset_cap = 1000000;
    if (page.page_size > 0 && (page.page - 1) > k_offset_cap / page.page_size) {
        return invalid(req, config, is_tls, "page is out of range");
    }
    const long long offset = (page.page - 1) * page.page_size;
    commands::args_builder args;
    args.add_raw("offset", std::to_string(offset));
    args.add_raw("limit", std::to_string(page.page_size));
    if (have_from) {
        args.add_raw("from", std::to_string(from_val));
    }
    if (have_to) {
        args.add_raw("to", std::to_string(to_val));
    }
    for (const char* name : k_audit_filter_params) {
        const auto it = by_name.find(name);
        if (it == by_name.end()) {
            continue;
        }
        if (!isFreeTextValue(it->second)) {
            return invalid(req,
                           config,
                           is_tls,
                           "invalid value for parameter: " + std::string(name));
        }
        args.add_string(name, it->second);
    }

    // 5. Execute as the session-derived caller. Authorization is the registry's
    //    (`audit.list` is `manage_users`, so a read-only session is refused
    //    `not_authorized` with no repository access).
    commands::CommandRequest request;
    request.v = 1;
    request.id = requestIdFromRequest(req);
    request.command = "audit.list";
    request.args_json = args.str();
    const commands::CommandResponse response =
        registry_->execute(caller, request);

    // 5b. Audit-of-audit (T-198): a successful OR `not_authorized`-denied read
    //     writes at most ONE bounded, values-free `audit.read` row per session
    //     per window — the command registry does not audit read commands, so
    //     the transport records it. No filter values are recorded. A `400` (bad
    //     parameters above) never reaches here, so a rejected request writes
    //     nothing.
    if (audit_sink_ != nullptr) {
        const bool denied = !response.ok
            && response.error.code
                == commands::CommandErrorCode::not_authorized;
        if (response.ok || denied) {
            storage::AdminAuditRecord row;
            row.occurred_at = std::chrono::duration_cast<std::chrono::seconds>(
                                  clock_->now().time_since_epoch())
                                  .count();
            row.console_user = caller.principal;
            row.transport = "admin";
            row.action = "audit.read";
            row.target_type = "audit_log";
            row.result = response.ok ? "ok" : "not_authorized";
            // Hashed peer (never the raw IP), the same mechanism as the
            // identity read-audit rows (T-174); absent when no peer/salt.
            if (!source_ip_hash.empty()) {
                row.source_ip_hash = source_ip_hash;
            }
            const std::uint32_t window =
                list_rate_window_seconds_ > 0 ? list_rate_window_seconds_ : 60U;
            audit_sink_->recordTransportEventBounded(
                row,
                sessionReadAuditDedupKey(
                    "audit.read", session_id, std::string(), std::string()),
                static_cast<std::int64_t>(window));
        }
    }

    // 6. Render. A failure maps through the as-built error-code -> HTTP table
    //    (`not_authorized` -> 403); a success reshapes the `{items,total}` body
    //    into the shared admin PageResponse envelope.
    if (!response.ok) {
        const commands::error_info& info =
            commands::error_info_for(response.error.code);
        return url_shortener::makeApiErrorResponse(
            req,
            config,
            is_tls,
            info.legacy_rest_status,
            http::legacy_error_code(response.error),
            response.error.message);
    }
    if (response.job.has_value()) {
        return internal(req, config, is_tls);
    }
    bool ok = false;
    PageResponse out = translator_.fromListResult(response.result_json, &ok);
    if (!ok) {
        return internal(req, config, is_tls);
    }
    out.page = page.page;
    out.page_size = page.page_size;
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(bhttp::status::ok), out.serialize(), "application/json");
}

http::BeastResponse AdminCommandEndpoints::runJobRoute(
    const AdminJobRoute& route,
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const commands::CallerContext& caller,
    const std::string& session_id,
    const std::string& source_ip_hash) const
{
    // 0. Per-session MUTATION rate budget (G9/T-232): export POSTs are
    // mutations
    //    and must not share the generous read budget. Over budget -> 429, no
    //    command runs and no record is created.
    http::BeastResponse limited;
    if (!allowMutation(session_id, req, config, is_tls, &limited)) {
        return limited;
    }

    // 1. No query parameters are accepted on a job route.
    if (!splitTarget(req).second.empty()) {
        return invalid(req,
                       config,
                       is_tls,
                       "query parameters are not accepted on this route");
    }

    // 2. Body-size cap BEFORE parsing (session/CSRF/Content-Type were enforced
    //    by the middleware before dispatch).
    if (req.body().size() > route.max_body_bytes) {
        return invalid(req, config, is_tls, "request body too large");
    }

    // 3. The body must be a JSON object (sanctioned scanner).
    commands::scan_limits limits;
    limits.max_bytes = route.max_body_bytes;
    limits.max_depth = 8;
    limits.max_members = 64;
    commands::scan_result body = commands::scan_object(req.body(), limits);
    if (!body.ok) {
        return invalid(
            req, config, is_tls, "request body must be a JSON object");
    }

    // 4. Forward body members VERBATIM as args (the command's ArgSpec rejects
    //    any it does not declare). A `path` member is REFUSED (the admin
    //    runtime is inline-only; it carries no allow_paths, D1/G4).
    commands::args_builder args;
    std::vector<std::string> field_names;
    for (const commands::json_member& member : body.members) {
        if (member.key == "path") {
            return invalid(
                req, config, is_tls, "path argument is not supported");
        }
        if (!isArgName(member.key)) {
            return invalid(req, config, is_tls, "invalid field name");
        }
        args.add_raw(member.key, member.raw);
        field_names.push_back(member.key);
    }

    // 5. Execute as the session-derived caller. Authorization is the registry's
    //    (`export.events` raises to `write`, so a read-only session is refused
    //    `not_authorized`). The submit is NOT auto-audited (export commands are
    //    non-mutating reads), so the transport writes the values-free submit
    //    row.
    commands::CommandRequest request;
    request.v = 1;
    request.id = requestIdFromRequest(req);
    request.command = route.command;
    request.args_json = args.str();
    const commands::CommandResponse response =
        registry_->execute(caller, request);

    // 5a. Zeroise the adapter-owned arg buffers after execute, matching the
    //     mutation route (T-188). Export args carry no secret today, but the
    //     scrub is uniform and defensive; the field NAMES captured above (not
    //     values) survive for the audit row.
    if (!request.args_json.empty()) {
        OPENSSL_cleanse(&request.args_json[0], request.args_json.size());
    }
    for (commands::json_member& member : body.members) {
        if (!member.raw.empty()) {
            OPENSSL_cleanse(&member.raw[0], member.raw.size());
        }
    }

    // 5b. Values-free submit audit row (D4, argument NAMES only). Written for
    //     both acceptance and failure so a reviewer sees every export request;
    //     the mutation budget bounds the row rate.
    if (audit_sink_ != nullptr) {
        std::sort(field_names.begin(), field_names.end());
        std::string fields = "[";
        for (std::size_t i = 0; i < field_names.size(); ++i) {
            if (i != 0) {
                fields += ",";
            }
            fields += jsonString(field_names[i]);
        }
        fields += "]";
        storage::AdminAuditRecord row;
        row.occurred_at = std::chrono::duration_cast<std::chrono::seconds>(
                              clock_->now().time_since_epoch())
                              .count();
        row.console_user = caller.principal;
        row.transport = "admin";
        row.action = route.command;
        row.target_type = "export";
        if (response.job.has_value()) {
            row.target_id = response.job->id;
        }
        row.result = response.ok
            ? std::string("ok")
            : std::string(commands::error_info_for(response.error.code).name);
        if (!source_ip_hash.empty()) {
            row.source_ip_hash = source_ip_hash;
        }
        if (!request.id.empty()) {
            row.request_id = request.id;
        }
        row.metadata_json = std::string("{\"fields\":") + fields + "}";
        audit_sink_->recordTransportEvent(row);
    }

    // 6. Render. A failure maps through the as-built error-code -> HTTP table
    //    (`not_authorized` 403, `busy` 503, `invalid_request` 400).
    if (!response.ok) {
        const commands::error_info& info =
            commands::error_info_for(response.error.code);
        return url_shortener::makeApiErrorResponse(
            req,
            config,
            is_tls,
            info.legacy_rest_status,
            http::legacy_error_code(response.error),
            response.error.message);
    }
    // A job route must receive a job response (the command is `kind == job`).
    if (!response.job.has_value()) {
        return internal(req, config, is_tls);
    }

    // 7. Record the job's owner (console USER principal, not the session, so a
    //    new session of the same user still reads it), required permission and
    //    command so the later `GET /exports/{id}` re-check (D3) can gate the
    //    result read and the terminal completion/failure audit (D4) can name
    //    the command and carry the job id.
    export_jobs_->record(response.job->id,
                         route.command,
                         route.required_permission,
                         caller.principal);

    // 8. The accepted-job envelope `202 {id,state}`.
    std::string out = "{\"id\":";
    out += jsonString(response.job->id);
    out += ",\"state\":";
    out +=
        jsonString(std::string(commands::job_state_name(response.job->state)));
    out += "}";
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(bhttp::status::accepted), out, "application/json");
}

http::BeastResponse AdminCommandEndpoints::runExportResultRoute(
    const std::string& job_id,
    const http::BeastRequest& req,
    const ServerConfig& config,
    bool is_tls,
    const commands::CallerContext& caller,
    const std::string& session_id,
    const std::string& source_ip_hash) const
{
    // 0. Per-session read rate budget (this is a GET read).
    http::BeastResponse limited;
    if (!allowRequest(session_id, req, config, is_tls, &limited)) {
        return limited;
    }

    // A values-free retrieval audit row (D4), bounded per session per window
    // like the identity read-audit, on BOTH a successful and a denied read. No
    // row content, no filter, no secret; carries the job id as its target.
    const auto write_retrieval_audit = [&](bool ok)
    {
        if (audit_sink_ == nullptr) {
            return;
        }
        storage::AdminAuditRecord row;
        row.occurred_at = std::chrono::duration_cast<std::chrono::seconds>(
                              clock_->now().time_since_epoch())
                              .count();
        row.console_user = caller.principal;
        row.transport = "admin";
        row.action = "export.result.read";
        row.target_type = "export";
        row.target_id = job_id;
        row.result = ok ? "ok" : "not_authorized";
        if (!source_ip_hash.empty()) {
            row.source_ip_hash = source_ip_hash;
        }
        const std::uint32_t window =
            list_rate_window_seconds_ > 0 ? list_rate_window_seconds_ : 60U;
        audit_sink_->recordTransportEventBounded(
            row,
            sessionReadAuditDedupKey("export.result.read",
                                     session_id,
                                     "export",
                                     "export.result.read"),
            static_cast<std::int64_t>(window));
    };

    // 1. D3 ownership/permission re-check BEFORE the job store is touched.
    //    Ownership is the console USER principal (so signing in again still
    //    reads the job) and the recorded permission is re-checked against the
    //    caller's CURRENT role (so a demotion revokes a raw-event result).
    //    Every refusal — unknown/evicted id, a job owned by another principal,
    //    or an insufficient role — is answered identically with `404 not_found`
    //    (byte-identical apart from the request id) so the response is no
    //    existence oracle (job ids are sequential). The refusal is still
    //    audited (bounded) so an operator can see probing.
    const ExportResultAccess access =
        export_jobs_->authorize(job_id, caller.control_set, caller.principal);
    if (access == ExportResultAccess::denied) {
        write_retrieval_audit(false);
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, toUnsigned(bhttp::status::not_found), "not_found", "export job not found");
    }

    // 2. Allowed: fetch the record via `job.get {id}` and return it verbatim
    //    (incl. `result.data`). Runs as the session caller (job.get is `read`;
    //    the D3 gate above already enforced the creating permission + owner).
    commands::args_builder args;
    args.add_string("id", job_id);
    commands::CommandRequest request;
    request.v = 1;
    request.id = requestIdFromRequest(req);
    request.command = "job.get";
    request.args_json = args.str();
    const commands::CommandResponse response =
        registry_->execute(caller, request);

    if (!response.ok) {
        // The record was evicted from the runner while still in the registry:
        // answer the SAME uniform `404 not_found` (the caller was entitled, but
        // the body is gone; indistinguishable from any other miss). No
        // retrieval row (no body was read, and the owner was entitled — not a
        // refusal).
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, toUnsigned(bhttp::status::not_found), "not_found", "export job not found");
    }
    if (response.job.has_value()) {
        return internal(req, config, is_tls);
    }
    const commands::scan_result scanned = commands::scan_object(
        response.result_json, commands::k_result_scan_limits);
    if (!scanned.ok) {
        return internal(req, config, is_tls);
    }

    // 2a. Terminal completion/failure audit (D4), admin-side so the row carries
    //     the job id — which a job body cannot know — and so the reused
    //     `link.export` is audited WITHOUT touching that shared command.
    //     Written exactly once per job (the registry's three-state latch) the
    //     first time the owner observes a terminal state, with argument NAMES
    //     only (here none; only the job id and a row count, both
    //     identifiers/counts, never values).
    //
    //     Fail-closed (close-review L1): the latch is consumed only after a
    //     SUCCESSFUL append, so if the row cannot be durably recorded this
    //     attempt (transient append failure, or a concurrent reader mid-append)
    //     we return 503 with NO body. The owner's retry then re-writes the row
    //     and, once it is durable, returns the body — the completion/failure
    //     row can never be permanently lost while the body leaves the server.
    if (!writeTerminalExportAudit(
            job_id, scanned, request.id, caller, source_ip_hash))
    {
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   toUnsigned(bhttp::status::service_unavailable),
                                                   "busy",
                                                   "service temporarily unavailable");
    }

    write_retrieval_audit(true);
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(bhttp::status::ok), response.result_json, "application/json");
}

bool AdminCommandEndpoints::writeTerminalExportAudit(
    const std::string& job_id,
    const commands::scan_result& record,
    const std::string& request_id,
    const commands::CallerContext& caller,
    const std::string& source_ip_hash) const
{
    if (audit_sink_ == nullptr) {
        return true;  // auditing disabled: no row owed, body may be returned
    }

    // Read the record's top-level `state` and (on terminal) the
    // `result`/`error` members straight off the scanned object, so a
    // `data`/referrer value that happens to contain `"state"` can never be
    // mistaken for the record's state.
    std::string state;
    const std::string* result_raw = nullptr;
    const std::string* error_raw = nullptr;
    for (const commands::json_member& member : record.members) {
        if (member.key == "state") {
            // Strip the surrounding quotes of the JSON string value. The job
            // record's `state` is always one of the fixed JobState enum labels
            // (queued/running/succeeded/failed/cancelled) — plain ASCII with no
            // escapes — so trimming one byte at each end is exact; this is not
            // a general JSON string unescape.
            if (member.raw.size() >= 2 && member.raw.front() == '"') {
                state = member.raw.substr(1, member.raw.size() - 2);
            }
        }
        else if (member.key == "result") {
            result_raw = &member.raw;
        }
        else if (member.key == "error") {
            error_raw = &member.raw;
        }
    }

    const bool succeeded = state == "succeeded";
    const bool failed = state == "failed" || state == "cancelled";
    if (!succeeded && !failed) {
        return true;  // still queued/running: nothing terminal to audit yet
    }

    // Claim the three-state latch; only the first terminal observation writes a
    // row. The latch is consumed (advanced to `written`) only after a
    // SUCCESSFUL append below, so a failed append is retried on the next read
    // (L1 fix).
    std::string command;
    const TerminalAuditClaim claim =
        export_jobs_->beginTerminalAudit(job_id, &command);
    switch (claim) {
        case TerminalAuditClaim::already_written:
        case TerminalAuditClaim::unknown:
            // Already durable, or the id was evicted (nothing left to
            // attribute): no row owed, the body may be returned.
            return true;
        case TerminalAuditClaim::writing:
            // A concurrent reader is appending the row right now: fail closed
            // so we neither duplicate it nor return the body before it is
            // durable.
            return false;
        case TerminalAuditClaim::claimed:
            break;  // we own the write
    }

    // RAII settle of the claimed latch (close-review N2): the row build below
    // uses non-noexcept string ops, so an exception (realistically only
    // std::bad_alloc) between here and the append would otherwise pin the latch
    // at `writing` forever and make this job's result a permanent 503. The
    // guard settles `false` on any such throw, reverting the latch to `none` so
    // the owner's retry re-claims and re-writes; on the normal path
    // markAppended() records the append's real outcome for the guard to settle.
    TerminalAuditGuard audit_guard(*export_jobs_, job_id);

    if (command.empty()) {
        // Defensive: nothing to attribute. Settle so the latch is not stuck
        // `writing`; treat as "nothing owed" (body may be returned).
        audit_guard.markAppended(true);
        return true;
    }

    storage::AdminAuditRecord row;
    row.occurred_at = std::chrono::duration_cast<std::chrono::seconds>(
                          clock_->now().time_since_epoch())
                          .count();
    row.console_user = caller.principal;
    row.transport = "admin";
    row.action = command + (succeeded ? ".completed" : ".failed");
    row.target_type = "export";
    row.target_id = job_id;
    if (succeeded) {
        row.result = "ok";
        // Row count is a count, never an argument value; emitted as
        // `{"rows":n}` when the result object begins with `{"rows":<n>` (all
        // three export kinds build it that way). Best-effort: omitted if not
        // parseable.
        const long long rows =
            result_raw != nullptr ? leadingResultRowCount(*result_raw) : -1;
        if (rows >= 0) {
            row.metadata_json =
                std::string("{\"rows\":") + std::to_string(rows) + "}";
        }
    }
    else {
        // The failure's canonical error-code name (never a message/value).
        row.result = error_raw != nullptr
            ? extractJsonStringField(*error_raw, "code").value_or("internal")
            : std::string("internal");
    }
    if (!source_ip_hash.empty()) {
        row.source_ip_hash = source_ip_hash;
    }
    if (!request_id.empty()) {
        row.request_id = request_id;
    }

    // Settle the latch on the append's outcome via the guard: `written` on
    // success (so later polls skip it) or back to `none` on failure (so the
    // next read retries it). On failure we return `false` so the caller
    // withholds the body (L1 fix); an exception before this point settles
    // `false` too (N2).
    const bool appended = audit_sink_->recordTransportEvent(row);
    audit_guard.markAppended(appended);
    return appended;
}

void AdminCommandEndpoints::recordIdentityRead(
    const std::string& target_type,
    const std::string& action,
    const std::string& target_id,
    const std::string& request_id,
    const std::string& session_id,
    const commands::CallerContext& caller,
    const std::string& source_ip_hash,
    bool ok) const
{
    if (audit_sink_ == nullptr) {
        return;
    }
    storage::AdminAuditRecord row;
    row.occurred_at = std::chrono::duration_cast<std::chrono::seconds>(
                          clock_->now().time_since_epoch())
                          .count();
    row.console_user = caller.principal;
    row.transport = "admin";
    row.action = action;
    if (!target_type.empty()) {
        row.target_type = target_type;
    }
    row.target_id = target_id;  // surrogate id (empty for a list); never a hash
    row.result = ok ? "ok" : "not_authorized";
    // The hashed peer (T-174): computed with the same ClientIdHasher mechanism
    // as the login/permission_denied rows; never the raw IP, never the salt.
    // Absent when no peer was available or the identity salt is empty.
    if (!source_ip_hash.empty()) {
        row.source_ip_hash = source_ip_hash;
    }
    if (!request_id.empty()) {
        row.request_id = request_id;
    }
    const std::uint32_t window =
        identity_rate_window_seconds_ > 0 ? identity_rate_window_seconds_ : 60U;
    // Reuse the as-built bounded transport-audit mechanism; one row per
    // (session, target_type, command) per window. Keyed on the session id (so
    // distinct sessions/users never share a key on the shared loopback peer)
    // with the target type as the subject, so a `visitor.get` and an `ip.get`
    // from the same session are counted separately (D2). Values-free: no hash,
    // no filter, no body.
    audit_sink_->recordTransportEventBounded(
        row,
        sessionReadAuditDedupKey(
            "identity_read", session_id, target_type, action),
        static_cast<std::int64_t>(window));
}

}  // namespace admin
}  // namespace url_shortener
