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

/**
 * @brief The shared admin filter vocabulary, parsed once for every list/
 * analytics route (ADR 0004 §7, plan C3).
 *
 * One generic parser (not one per endpoint). Absent fields stay `std::nullopt`;
 * each present value is bounds/charset-validated by @ref parse. Identity-side
 * filters (`visitor_profile_id`, `fingerprint_id`, `ip_id`, `referrer_domain`,
 * `risk_level`) are 0002-owned parameters consumed by the identity/analytics
 * commands (tasks 03.0-05.0); they are **not** forwarded to `link.list` by the
 * query translator, but they are still parsed and validated here so a single
 * parser serves every route.
 */
struct AdminFilter
{
    ///< Link slug filter (`[A-Za-z0-9_-]{1,64}`); folds into `q` on link lists.
    std::optional<std::string> short_code;

    ///< Target-domain filter (free text); folds into `q` on link lists.
    std::optional<std::string> target_domain;

    ///< Lifecycle status filter; validated as free text, enum-validated by the
    ///< command.
    std::optional<std::string> status;

    ///< Exact-match tag filter (free text).
    std::optional<std::string> tag;

    ///< Exact-match campaign filter (free text).
    std::optional<std::string> campaign;

    ///< Case-insensitive substring filter on slug/target URL (free text).
    std::optional<std::string> q;

    ///< Visitor-profile id filter (`[A-Za-z0-9_-]{1,64}`); identity-side.
    std::optional<std::string> visitor_profile_id;

    ///< Fingerprint id filter (`[A-Za-z0-9_-]{1,64}`); identity-side.
    std::optional<std::string> fingerprint_id;

    ///< IP-address id filter (`[A-Za-z0-9_-]{1,64}`); identity-side.
    std::optional<std::string> ip_id;

    ///< Referrer-domain filter (free text); identity-side.
    std::optional<std::string> referrer_domain;

    ///< Risk-level filter (free text); identity-side.
    std::optional<std::string> risk_level;

    ///< Fingerprint-provider filter (identity-side, Task 05.0/02). Exact match
    ///< against the stored provider allowlist (`noop`/`thumbmark`/...):
    ///< validated here against the conservative token grammar `[a-z0-9_]{1,64}`
    ///< (non-empty, no control bytes), not forwarded as free text. Consumed by
    ///< `fingerprint.list`.
    std::optional<std::string> provider;

    ///< Exact HTTP status-code filter for `analytics.link_events` (Task
    ///< 04.0/02): validated here as 1..3 ASCII digits; the command enforces the
    ///< 100..599 range. Carried as a string because the generic list route
    ///< forwards filters as string args.
    std::optional<std::string> status_code;

    /**
     * @brief Parses the filter vocabulary from the decoded query parameters.
     *
     * Reads only the recognized filter keys from @p params; every other key is
     * the endpoint's concern (pagination/time-range or an unknown-parameter
     * rejection). Each present value is validated: id-shaped fields against
     * `[A-Za-z0-9_-]{1,64}`, hostname-shaped fields (`target_domain`,
     * `referrer_domain`) against the DNS-label grammar (see @ref
     * isHostnameValue) and **normalised to lower case**, and the remaining
     * free-text fields against "at most 128 bytes, no control bytes". A
     * violation renders @p error via `makeApiErrorResponse` (code
     * `invalid_request`) and returns `false`. Never trusts the client's own
     * limits (it re-enforces them).
     *
     * @param params The decoded query parameters.
     * @param req The incoming admin request, for the error envelope's request
     * id.
     * @param config Server configuration threaded to the response helpers.
     * @param is_tls `true` on a TLS admin connection.
     * @param[out] out Receives the parsed filter on success; untouched on
     * failure. Must be non-null.
     * @param[out] error Receives the rendered `400 invalid_request` response on
     * failure; untouched on success. Must be non-null.
     * @return `true` with @p out populated on success; `false` with @p error
     * rendered on the first malformed value.
     * @note A static factory: it reads no instance state (review follow-up
     * item 10).
     */
    static bool parse(const std::vector<http::query_param>& params,
                      const http::BeastRequest& req,
                      const ServerConfig& config,
                      bool is_tls,
                      AdminFilter* out,
                      http::BeastResponse* error);
};

/**
 * @brief Returns the parsed value of the filter named @p name on @p filter, for
 * the generic (per-route declarative) query translator.
 *
 * Maps a wire filter name (`short_code`, `status`, `target_domain`, ...) to the
 * corresponding @ref AdminFilter member without the translator needing a
 * hand-written switch per command, so a route's declared filter set alone
 * drives which values are forwarded (review follow-up items 1/3).
 * @param filter The parsed filter vocabulary.
 * @param name A filter key (one of @ref adminFilterNames).
 * @return A pointer to the member `std::optional<std::string>` for @p name, or
 * `nullptr` when @p name is not a known filter key. The pointer is valid only
 * as long as @p filter is alive.
 */
const std::optional<std::string>* adminFilterValue(const AdminFilter& filter,
                                                   const std::string& name);

/**
 * @brief The recognized filter parameter names, for the endpoint's
 * unknown-parameter rejection.
 * @return The ordered vocabulary of filter keys.
 */
const std::vector<std::string>& adminFilterNames();

/**
 * @brief Whether @p value matches the id grammar `[A-Za-z0-9_-]{1,64}`.
 * @param value The candidate id/short-code value.
 * @return `true` when 1..64 chars all in `[A-Za-z0-9_-]`; `false` otherwise.
 */
bool isIdValue(const std::string& value);

/**
 * @brief Whether @p value is acceptable free text: at most 128 bytes and no
 * control bytes (`< 0x20` or `0x7F`).
 * @param value The candidate free-text value.
 * @return `true` when within the length cap and free of control bytes; `false`
 * otherwise.
 */
bool isFreeTextValue(const std::string& value);

/**
 * @brief Whether @p value matches the conservative provider token grammar
 * `[a-z0-9_]{1,64}` (Task 05.0/02).
 *
 * Stored providers are a fixed allowlist (`noop`, `thumbmark`, ...), so the
 * `provider` filter is validated as a lower-case token rather than free text: a
 * tighter surface than @ref isFreeTextValue (no spaces, no upper case, no
 * control bytes, 1..64 bytes).
 * @param value The candidate provider value.
 * @return `true` when 1..64 chars all in `[a-z0-9_]`; `false` otherwise,
 * including for an empty value.
 */
bool isProviderValue(const std::string& value);

/**
 * @brief Whether @p value is a syntactically valid DNS hostname token.
 *
 * Case-insensitive match of `[A-Za-z0-9]([A-Za-z0-9.-]{0,251}[A-Za-z0-9])?`
 * (so 1..253 bytes, starting and ending alphanumeric) with the extra DNS
 * label rules: no consecutive dots, every dot-separated label is 1..63 bytes,
 * and no label starts or ends with a hyphen (review follow-up item 2). Used to
 * validate the `target_domain`/`referrer_domain` filters as hostnames rather
 * than arbitrary free text. A dedicated admin-filter helper rather than
 * `core/utils.hpp`'s `isPrivateHost`/`normalizeTargetUrl`: those classify an
 * address or parse a full URL, neither of which validates a bare hostname
 * token's label grammar.
 * @param value The candidate hostname value.
 * @return `true` when @p value satisfies the hostname grammar; `false`
 * otherwise, including for an empty value.
 */
bool isHostnameValue(const std::string& value);

}  // namespace admin
}  // namespace url_shortener
