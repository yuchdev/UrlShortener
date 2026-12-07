#pragma once

#include <optional>
#include <string>

#include "url_shortener/admin/query/page_request.hpp"

namespace url_shortener
{
namespace admin
{

/**
 * @brief The single list-response envelope every admin list route returns (ADR
 * 0004 §6, plan C3 wire format), reused by every later task without a
 * per-endpoint DTO.
 *
 * Serializes to exactly `{"items":[...],"total":n,"page":n,"page_size":n}`. The
 * items are carried as the **already-serialized** JSON array text produced by
 * the underlying command (e.g. `link.list`'s `items` array), embedded verbatim
 * so no item is ever re-encoded (the command layer is the single source of truth
 * for item shape, contract C1). `total` is the command's reported total;
 * `page`/`page_size` are echoed from the (clamped) request, so the client sees
 * the page size that was actually applied.
 */
struct PageResponse
{
    ///< Verbatim JSON array text for `items`, including the surrounding
    ///< brackets (e.g. `[]` or `[{...},{...}]`). Must be a well-formed JSON
    ///< array; embedded without re-encoding.
    std::string items_json = "[]";

    ///< Total number of matching records reported by the command, independent
    ///< of the returned page.
    long long total = 0;

    ///< The 1-based page index echoed from the request; defaults to the first
    ///< page so a default-constructed envelope serializes a sane wire value.
    long long page = 1;

    ///< The applied page size echoed from the (clamped) request; defaults to
    ///< @ref k_admin_default_page_size so a default-constructed envelope
    ///< serializes a sane wire value rather than `0` (review follow-up item 8).
    long long page_size = k_admin_default_page_size;

    ///< Optional top-level `tracking.available` flag (Task 04.0/02 ruling a).
    ///< Set only for list routes whose command carries a top-level
    ///< `tracking.available` (`analytics.links`, `analytics.link_visitors`), so a
    ///< console never infers "not collected" from zeros; absent (and so **not**
    ///< serialized) for every other list route (e.g. `url-pairs`), keeping their
    ///< wire shape unchanged.
    std::optional<bool> tracking_available;

    ///< Optional top-level `truncated` flag (Task 04.0/02). Set only for list
    ///< routes whose command carries a top-level `truncated` boolean
    ///< (`analytics.link_referrers`), signalling the bounded scan stopped before
    ///< reading every matching event; absent (not serialized) for every other
    ///< list route.
    std::optional<bool> truncated;

    /**
     * @brief Renders the envelope as its exact wire JSON.
     * @return `{"items":<items_json>,"total":n,"page":n,"page_size":n}` with
     * @ref items_json embedded verbatim and the three counts as JSON integers,
     * plus a trailing `,"truncated":<bool>` when @ref truncated is set and
     * `,"tracking":{"available":<bool>}` when @ref tracking_available is set.
     */
    std::string serialize() const;
};

}  // namespace admin
}  // namespace url_shortener
