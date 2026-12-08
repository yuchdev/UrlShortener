#pragma once

#include <string>
#include <vector>

#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/admin/query/admin_filter_parser.hpp"
#include "url_shortener/admin/query/page_request.hpp"
#include "url_shortener/admin/query/page_response.hpp"
#include "url_shortener/admin/query/time_range.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/handler_types.hpp"

namespace url_shortener
{
namespace admin
{

/**
 * @brief Translates the admin API's pagination/sort/filter vocabulary into a
 * `commands::args_builder` for a registry-backed list command, and the
 * command's result back into a @ref PageResponse (ADR 0004 §6/§7, plan C3).
 *
 * The single place that bridges the admin wire format and the command `args`
 * object. It carries **no per-command business logic** (contract C1) — it is a
 * mechanical, route-driven mapping plus the shared `invalid_request` error
 * envelope. Everything command-specific comes from the @ref AdminListRoute
 * descriptor passed in (its filter set, mappings, fold groups, sort allowlist
 * and time-range acceptance), never from code here:
 * - `offset = (page - 1) * page_size` (overflow-guarded), `limit = page_size`
 *   (`1..500`, the same cap as `link.list`);
 * - `sort_by -> sort` (validated against the route's allowlist; any other value
 *   is `invalid_request`), `sort_direction -> order`;
 * - each of the route's declared filters is forwarded under its mapped command
 *   arg; filters sharing one arg form a **fold group** (at most one may be
 *   supplied, else `invalid_request`);
 * - when the route accepts a time range, `from`/`to`/`bucket`/`timezone` are
 *   forwarded under the route's mapped arg names.
 *
 * The translator is stateless; all methods are `const`.
 */
class AdminQueryTranslator
{
public:
    /**
     * @brief Builds the `args` object for a list command from the route
     * descriptor, the parsed page request, filter and time range.
     *
     * Validates `sort_by` against @p route's allowlist, forwards each declared
     * filter under its mapped arg (resolving fold groups), and — when the route
     * accepts a time range — forwards `from`/`to`/`bucket`/`timezone`. On a bad
     * field it renders @p error via `makeApiErrorResponse` (code
     * `invalid_request`) and returns `false`; it never throws for expected
     * input.
     *
     * @param route The route descriptor: the sole source of command-specific
     * mapping (filters, folds, sort allowlist, time-range acceptance).
     * @param page The parsed, validated pagination/sort request.
     * @param filter The parsed, validated filter vocabulary (only the route's
     * declared filters can have been accepted by the endpoint).
     * @param time_range The parsed, validated time range; ignored unless
     * @ref AdminListRoute::accepts_time_range is set.
     * @param req The incoming admin request, for the error envelope's request
     * id.
     * @param config Server configuration threaded to the response helpers.
     * @param is_tls `true` on a TLS admin connection.
     * @param[out] out Receives the assembled args; only written on success.
     * Must be non-null and empty.
     * @param[out] error Receives the rendered `400 invalid_request` response on
     * failure; untouched on success. Must be non-null.
     * @return `true` with @p out populated on success; `false` with @p error
     * rendered when `sort_by` is not in the route's allowlist, when more than
     * one filter of a fold group is supplied, or when the derived `offset`
     * would exceed the command's offset cap (overflow guard).
     */
    bool toListArgs(const AdminListRoute& route,
                    const PageRequest& page,
                    const AdminFilter& filter,
                    const TimeRange& time_range,
                    const http::BeastRequest& req,
                    const ServerConfig& config,
                    bool is_tls,
                    commands::args_builder* out,
                    http::BeastResponse* error) const;

    /**
     * @brief Projects a successful list command's result JSON into a
     * @ref PageResponse view.
     *
     * Parses the trusted command result (`{"items":[...],"offset":n,"limit":n,
     * "total":n}`) with the sanctioned command scanner under the looser
     * trusted- result limits, copying the `items` array text verbatim and
     * reading `total`. The caller sets @ref PageResponse::page / @ref
     * PageResponse::page_size from the (clamped) request. `total` must be
     * present and be a non-negative integer token of 1..18 decimal digits
     * (within `int64` range): a negative, fractional, exponent, missing or
     * over-long `total` — or an `items` member that is not an array — is a
     * handler programming error, so @p ok is set to `false` and an empty page
     * is returned (the endpoint renders `500 internal_error`, never a 200 with
     * a bad body and never an exception, review follow-up item 4).
     *
     * @param result_json The command's `result_json` (trusted, produced by the
     * handler).
     * @param[out] ok Set to `true` on a well-formed result, `false` otherwise.
     * Must be non-null.
     * @return The projected page (items + total) on success; a default
     * (empty-items, zero-total) page when @p ok is `false`.
     */
    PageResponse fromListResult(const std::string& result_json, bool* ok) const;
};

}  // namespace admin
}  // namespace url_shortener
