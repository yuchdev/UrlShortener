#pragma once

#include <string>
#include <vector>

#include "url_shortener/core/config.hpp"
#include "url_shortener/http/handler_types.hpp"
#include "url_shortener/http/query_params.hpp"

namespace url_shortener
{
namespace admin
{

/**
 * @brief The shared analytics time window every admin analytics route parses
 * (ADR 0004 §5/§7, plan C3 wire format).
 *
 * `from`/`to` are UTC epoch seconds with `to` **inclusive**; `bucket` is one of
 * `hour`, `day`, `week` (`minute` is dropped, ADR 0004 §5/§12); the span is
 * capped at **366 days** (matching `AggregateQueryValidator`). `timezone` is an
 * IANA name whose **syntax** is validated (bounded length, conservative charset)
 * but bucketing stays UTC in this milestone. An impossible range (`from` after
 * `to`, an over-cap span, an unsupported bucket, or a malformed timezone) is
 * answered with `400 invalid_request` via `makeApiErrorResponse`; this primitive
 * never throws for expected input.
 *
 * Each field is independently optional (all four keys may be absent), matching
 * the `from?`/`to?`/`bucket?` analytics command args; @ref present records
 * whether a `from`/`to` pair was supplied so the translator can forward it.
 */
struct TimeRange
{
    ///< Inclusive window start, UTC epoch seconds. Meaningful only when
    ///< @ref present.
    long long from = 0;

    ///< Inclusive window end, UTC epoch seconds. Meaningful only when
    ///< @ref present.
    long long to = 0;

    ///< `true` when both `from` and `to` were supplied and validated.
    bool present = false;

    ///< Bucket granularity (`hour`/`day`/`week`); empty when `bucket` was
    ///< omitted.
    std::string bucket;

    ///< Validated IANA timezone name; empty when `timezone` was omitted.
    std::string timezone;

    /**
     * @brief Parses `from`/`to`/`bucket`/`timezone` from the decoded query
     * parameters.
     *
     * @param params The decoded query parameters.
     * @param req The incoming admin request, for the error envelope's request
     * id.
     * @param config Server configuration threaded to the response helpers.
     * @param is_tls `true` on a TLS admin connection.
     * @param[out] out Receives the parsed range on success; untouched on
     * failure. Must be non-null.
     * @param[out] error Receives the rendered `400 invalid_request` response on
     * failure; untouched on success. Must be non-null.
     * @return `true` with @p out populated on success; `false` with @p error
     * rendered when: only one of `from`/`to` is present; `from`/`to` is not a
     * non-negative integer; `from` or `to` exceeds
     * @ref k_admin_max_epoch_seconds; `from` is after `to`; the span exceeds 366
     * days; `bucket` is not `hour`/`day`/`week`; or `timezone` fails the IANA
     * syntax check.
     * @note A static factory: it reads no instance state (review follow-up
     * item 10).
     */
    static bool parse(const std::vector<http::query_param>& params,
                      const http::BeastRequest& req,
                      const ServerConfig& config,
                      bool is_tls,
                      TimeRange* out,
                      http::BeastResponse* error);
};

///< Maximum analytics span in seconds (366 days, matching
///< `AggregateQueryValidator`'s cap).
constexpr long long k_admin_max_range_seconds = 366LL * 24LL * 60LL * 60LL;

///< Inclusive upper bound on an accepted `from`/`to` epoch (4,000,000,000 s,
///< ~2096-10-02 UTC). Rejected at the HTTP layer so the service's `to + 1`
///< conversion and span arithmetic can never approach `long long` overflow
///< (Task 03.0 review item 2); mirrors
///< `admin::AdminAnalyticsService::k_max_epoch_seconds`.
constexpr long long k_admin_max_epoch_seconds = 4'000'000'000LL;

/**
 * @brief Whether @p name is a syntactically valid IANA timezone name.
 *
 * Conservative validation only (bucketing stays UTC this milestone): non-empty,
 * at most 64 bytes, each byte in `[A-Za-z0-9_+/-]`, no `..` segment, and not
 * starting or ending with `/`. This rejects control bytes and path-traversal
 * shapes without attempting to resolve the zone.
 * @param name The candidate timezone name.
 * @return `true` when @p name passes the syntax check; `false` otherwise.
 */
bool isValidTimezoneName(const std::string& name);

}  // namespace admin
}  // namespace url_shortener
