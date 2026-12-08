#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace url_shortener
{
namespace admin
{

/**
 * @brief A parsed-and-shaped `sort_by` + `sort_direction` directive for an
 * admin list route (ADR 0004 §6/§7, plan C3 wire format).
 *
 * The ruled wire format requires `sort_by` and `sort_direction` to be supplied
 * **both or neither**; @ref present records which of those two states holds.
 * The
 * @ref field token is **not** yet checked against a per-list allowlist here — a
 * list route declares its own allowlist and the query translator validates
 * @ref field against it (so an identical `SortSpec` can be reused by every list
 * route). @ref ascending encodes the direction; `false` (descending) is the
 * neutral default applied when @ref present is `false`.
 */
struct SortSpec
{
    ///< The requested sort field token exactly as supplied (e.g. `created_at`).
    ///< Empty when @ref present is `false`. Not allowlist-validated here.
    std::string field;

    ///< `true` for `sort_direction=asc`, `false` for `desc`. Meaningless (left
    ///< `false`) when @ref present is `false`.
    bool ascending = false;

    ///< `true` only when both `sort_by` and `sort_direction` were supplied and
    ///< syntactically valid; `false` when neither was supplied.
    bool present = false;
};

/**
 * @brief The `sort_by` allowlist for the URL-pair / link list routes.
 *
 * Exactly the fields `link.list` orders by (`sort` enum: `created_at`, `slug`,
 * `updated_at`), so the admin wire allowlist and the command's accepted values
 * can never drift. Returned by reference to a function-local static.
 * @return The ordered allowlist `{created_at, slug, updated_at}`.
 */
const std::vector<std::string>& linkListSortFields();

/**
 * @brief Whether @p field is a member of @p allowlist.
 *
 * Case-sensitive exact match, mirroring the command layer's enumeration
 * `ArgSpec` comparison, so a value the admin layer accepts is always a value
 * the command accepts.
 * @param allowlist The per-list set of accepted sort fields.
 * @param field The candidate sort field token.
 * @return `true` when @p field equals one of @p allowlist's entries; `false`
 * otherwise, including for an empty @p field.
 */
bool isAllowedSortField(const std::vector<std::string>& allowlist,
                        std::string_view field);

}  // namespace admin
}  // namespace url_shortener
