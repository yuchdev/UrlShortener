#pragma once

#include <string>
#include <vector>

namespace url_shortener
{
namespace admin
{

/**
 * @brief Read-only metadata for one admin route (mirrors
 * `http::RouteEntryView`).
 */
struct AdminRouteEntry
{
    ///< HTTP method string, e.g. `GET` or `POST`.
    std::string method;

    ///< URI template registered with the admin router.
    std::string path_pattern;

    ///< Stable metrics/logging route label.
    std::string route_label;
};

/**
 * @brief The admin router's route metadata, kept **separate** from the public
 * `http::RouteRegistry` (ADR 0004 §1).
 *
 * Admin routes are intentionally NOT added to the public `RouteRegistry` that
 * drives `docs/api/README.md`, so the public listener's generated docs and its
 * generic `/{path}` URI-store fallback never reference `/admin/...` (threat
 * model T-141/R13). This registry exists so admin API docs can be generated
 * independently in a later task; in 01.0 it is the canonical list of the admin
 * routes the builder registers.
 */
class AdminRouteRegistry
{
public:
    /**
     * @brief The admin routes registered by `AdminRouterBuilder`, first-match
     * order.
     * @return A copy of the admin route metadata entries.
     */
    static std::vector<AdminRouteEntry> routes();
};

}  // namespace admin
}  // namespace url_shortener
