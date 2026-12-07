#pragma once

#include <cstddef>
#include <vector>

#include "url_shortener/admin/query/sort_spec.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/handler_types.hpp"
#include "url_shortener/http/query_params.hpp"

namespace url_shortener
{
namespace admin
{

/**
 * @brief The shared pagination + sort request every admin list route parses its
 * query string into (ADR 0004 §6, plan C3 wire format).
 *
 * Defaults and bounds (ruled 2026-12-02): `page` is 1-based (default `1`),
 * `page_size` is `1..500` (default `50`) and a value **above** 500 is **capped**
 * to 500, not rejected (ruling). `sort_by`/`sort_direction` are supplied both or
 * neither; the field token is allowlist-validated later by the query translator
 * (per-list), not here. Every other failure (a non-integer or below-range value,
 * exactly one of the sort pair, an unknown `sort_direction`) is answered with
 * `400 invalid_request` in the common envelope (`makeApiErrorResponse`); this
 * primitive never throws for expected input.
 */
struct PageRequest
{
    ///< 1-based page index; always `>= 1` after a successful @ref parse.
    long long page = 1;

    ///< Page size in `1..500`; a request above 500 is capped to 500.
    long long page_size = 50;

    ///< Parsed `sort_by`/`sort_direction`; @ref SortSpec::present is `false`
    ///< when neither was supplied.
    SortSpec sort;

    /**
     * @brief Parses `page`/`page_size`/`sort_by`/`sort_direction` from the
     * already-decoded query parameters.
     *
     * Reads only those four keys from @p params (every value is already
     * percent-decoded and the endpoint has already rejected duplicate names, so
     * each key appears at most once). Validates and caps per the wire format and,
     * on any violation, renders @p error via `makeApiErrorResponse` with code
     * `invalid_request` and returns `false`.
     *
     * @param params The decoded query parameters (name/value pairs).
     * @param req The incoming admin request, for the error envelope's request
     * id.
     * @param config Server configuration threaded to the response helpers.
     * @param is_tls `true` on a TLS admin connection.
     * @param[out] out Receives the parsed request on success; untouched on
     * failure. Must be non-null.
     * @param[out] error Receives the rendered `400 invalid_request` response on
     * failure; untouched on success. Must be non-null.
     * @return `true` with @p out populated on success; `false` with @p error
     * rendered when `page`/`page_size` is non-integer or below range, when only
     * one of `sort_by`/`sort_direction` is present, or when `sort_direction` is
     * neither `asc` nor `desc`.
     * @note A static factory: it reads no instance state (review follow-up
     * item 10).
     */
    static bool parse(const std::vector<http::query_param>& params,
                      const http::BeastRequest& req,
                      const ServerConfig& config,
                      bool is_tls,
                      PageRequest* out,
                      http::BeastResponse* error);
};

///< Default page size when `page_size` is omitted (plan C3).
constexpr long long k_admin_default_page_size = 50;

///< Hard upper bound on `page_size`; a larger value is capped, not rejected.
constexpr long long k_admin_max_page_size = 500;

}  // namespace admin
}  // namespace url_shortener
