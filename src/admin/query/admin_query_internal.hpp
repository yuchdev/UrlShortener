#pragma once

#include <optional>
#include <string>
#include <vector>

#include "url_shortener/core/config.hpp"
#include "url_shortener/http/handler_types.hpp"
#include "url_shortener/http/query_params.hpp"

namespace url_shortener
{
namespace admin
{
namespace internal
{

/**
 * @brief Finds the first (and, after the endpoint's duplicate rejection, only)
 * value for a query-parameter key.
 *
 * The one shared lookup used by every admin query primitive
 * (@ref PageRequest / @ref AdminFilter / @ref TimeRange) and the query
 * translator, so the scan logic is defined once (review follow-up item 7).
 * @param params The decoded query parameters.
 * @param name The key to look up.
 * @return The value when present; `std::nullopt` when the key is absent.
 */
std::optional<std::string> find_param(
    const std::vector<http::query_param>& params, const std::string& name);

/**
 * @brief Renders the shared `400 invalid_request` response via
 * `makeApiErrorResponse`.
 *
 * The one error-envelope helper the admin query primitives share so the code,
 * status and shape never drift between them (review follow-up item 7). The
 * message carries no untrusted parameter value.
 * @param req The incoming admin request, for the error envelope's request id.
 * @param config Server configuration threaded to the response helper.
 * @param is_tls `true` on a TLS admin connection.
 * @param message The fixed, value-free human message.
 * @return The rendered `400 invalid_request` response.
 */
http::BeastResponse invalid(const http::BeastRequest& req,
                            const ServerConfig& config,
                            bool is_tls,
                            const std::string& message);

/**
 * @brief Parses a non-negative base-10 integer with no sign and no overflow
 * risk.
 *
 * Accepts `^[0-9]{1,18}$` (18 digits always fit `long long`, so the conversion
 * can never overflow), so a sign, a non-digit, an empty value, a fractional or
 * exponent token, or a 19+ digit value is rejected. Leading zeros are tolerated
 * and interpreted as decimal (`007` -> 7), never octal. The one shared
 * non-negative integer parser reused by pagination, the analytics time range,
 * and the trusted-result `total` guard (review follow-up items 4 and 7).
 * @param value The decoded parameter value.
 * @return The parsed value on success; `std::nullopt` when @p value is not 1..18
 * ASCII digits.
 */
std::optional<long long> parse_nonneg_int(const std::string& value);

}  // namespace internal
}  // namespace admin
}  // namespace url_shortener
