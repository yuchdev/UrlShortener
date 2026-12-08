#include <ostream>  // Beast's verb.hpp operator<< needs a complete std::ostream.

#include "url_shortener/admin/http/admin_list_route.hpp"

#include "url_shortener/admin/query/sort_spec.hpp"

namespace url_shortener
{
namespace admin
{

AdminListRoute urlPairsListRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/url-pairs";
    route.command = "link.list";
    route.sort_allowlist = linkListSortFields();
    route.filters = {
        {"status", "status", false},
        {"tag", "tag", false},
        {"campaign", "campaign", false},
        // q folding: short_code and target_domain fold into q, mutually
        // exclusive (ADR 0004 §7).
        {"q", "q", true},
        {"short_code", "q", true},
        {"target_domain", "q", true},
    };
    route.accepts_time_range = false;
    return route;
}

AdminObjectRoute analyticsOverviewObjectRoute()
{
    AdminObjectRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/analytics/overview";
    route.command = "analytics.overview";
    route.filters = {
        {"slug", "slug"},
        {"link_id", "link_id"},
    };
    route.accepts_time_range = true;
    route.from_arg = "from";
    route.to_arg = "to";
    route.bucket_arg = "bucket";
    return route;
}

AdminObjectRoute urlPairDetailRoute()
{
    AdminObjectRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/url-pairs/{slug}";
    route.path_param_arg = "slug";
    route.command = "link.get";
    route.accepts_time_range = false;
    return route;
}

AdminMutationRoute urlPairUpdateRoute()
{
    AdminMutationRoute route;
    route.method = boost::beast::http::verb::patch;
    route.path = "/admin/api/v1/url-pairs/{slug}";
    route.path_param_arg = "slug";
    route.command = "link.update";
    route.max_body_bytes = 16384;
    return route;
}

AdminListRoute analyticsLinksListRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/analytics/links";
    route.command = "analytics.links";
    route.sort_allowlist = linkListSortFields();
    route.filters = {
        {"status", "status", false},
        {"tag", "tag", false},
        {"campaign", "campaign", false},
        {"q", "q", true},
        {"short_code", "q", true},
        {"target_domain", "q", true},
    };
    route.accepts_time_range = true;  // from/to scope the identity figures
    route.from_arg = "from";
    route.to_arg = "to";
    return route;
}

AdminObjectRoute analyticsLinkDetailRoute()
{
    AdminObjectRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/analytics/links/{slug}";
    route.path_param_arg = "slug";
    route.command = "analytics.link";
    route.accepts_time_range = true;
    route.from_arg = "from";
    route.to_arg = "to";
    return route;
}

AdminObjectRoute analyticsLinkTimeseriesRoute()
{
    AdminObjectRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/analytics/links/{slug}/timeseries";
    route.path_param_arg = "slug";
    route.command = "analytics.link_timeseries";
    route.accepts_time_range = true;
    route.from_arg = "from";
    route.to_arg = "to";
    route.bucket_arg = "bucket";
    return route;
}

AdminListRoute analyticsLinkReferrersRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/analytics/links/{slug}/referrers";
    route.path_param_arg = "slug";
    route.command = "analytics.link_referrers";
    // No client-chosen sort column (fixed count-desc ordering in the port).
    route.sort_allowlist = {};
    route.filters = {};
    route.accepts_time_range = true;
    route.from_arg = "from";
    route.to_arg = "to";
    return route;
}

AdminListRoute analyticsLinkVisitorsRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/analytics/links/{slug}/visitors";
    route.path_param_arg = "slug";
    route.command = "analytics.link_visitors";
    route.sort_allowlist = {};
    route.filters = {};
    route.accepts_time_range = false;
    return route;
}

AdminListRoute analyticsLinkEventsRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/analytics/links/{slug}/events";
    route.path_param_arg = "slug";
    route.command = "analytics.link_events";
    // Newest-first only; no client-chosen sort column (threat-model-aligned).
    route.sort_allowlist = {};
    route.filters = {
        {"status_code", "status_code", false},
    };
    route.accepts_time_range = true;
    route.from_arg = "from";
    route.to_arg = "to";
    return route;
}

AdminListRoute consoleUsersListRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/console-users";
    route.command = "user.list";
    route.sort_allowlist = {"username", "created_at"};
    route.filters = {};
    route.accepts_time_range = false;
    return route;
}

AdminMutationRoute consoleUsersCreateRoute()
{
    AdminMutationRoute route;
    route.method = boost::beast::http::verb::post;
    route.path = "/admin/api/v1/console-users";
    // No template token; `slug` is only a non-colliding sentinel here (the body
    // carries `username`/`password`/`role`, never `slug`).
    route.path_param_arg = "slug";
    route.command = "user.create";
    route.max_body_bytes = 16384;
    return route;
}

AdminMutationRoute consoleUserSetRoleRoute()
{
    AdminMutationRoute route;
    route.method = boost::beast::http::verb::patch;
    route.path = "/admin/api/v1/console-users/{username}";
    route.path_param_arg = "username";
    route.command = "user.set_role";
    route.max_body_bytes = 16384;
    return route;
}

AdminMutationRoute consoleUserResetPasswordRoute()
{
    AdminMutationRoute route;
    route.method = boost::beast::http::verb::post;
    route.path = "/admin/api/v1/console-users/{username}/reset-password";
    route.path_param_arg = "username";
    route.command = "user.reset_password";
    route.max_body_bytes = 16384;
    return route;
}

AdminMutationRoute consoleUserDisableRoute()
{
    AdminMutationRoute route;
    route.method = boost::beast::http::verb::post;
    route.path = "/admin/api/v1/console-users/{username}/disable";
    route.path_param_arg = "username";
    route.command = "user.disable";
    route.max_body_bytes = 16384;
    return route;
}

AdminMutationRoute consoleUserEnableRoute()
{
    AdminMutationRoute route;
    route.method = boost::beast::http::verb::post;
    route.path = "/admin/api/v1/console-users/{username}/enable";
    route.path_param_arg = "username";
    route.command = "user.enable";
    route.max_body_bytes = 16384;
    return route;
}

AdminListRoute visitorProfilesListRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/visitor-profiles";
    route.command = "visitor.list";
    route.sort_allowlist = {"last_seen_at",
                            "first_seen_at",
                            "redirect_count",
                            "current_risk_score"};
    route.filters = {
        {"risk_level", "risk_level", false},
    };
    route.accepts_time_range = false;
    route.identity = true;
    route.identity_target_type = "visitor";
    return route;
}

AdminObjectRoute visitorProfileDetailRoute()
{
    AdminObjectRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/visitor-profiles/{id}";
    route.path_param_arg = "id";
    route.command = "visitor.get";
    route.filters = {};
    route.accepts_time_range = false;
    route.identity = true;
    route.identity_target_type = "visitor";
    return route;
}

std::vector<AdminListRoute> visitorProfileRelatedRoutes()
{
    std::vector<AdminListRoute> routes;
    for (const char* relation : {"events", "fingerprints", "ips"}) {
        AdminListRoute route;
        route.method = boost::beast::http::verb::get;
        route.path =
            std::string("/admin/api/v1/visitor-profiles/{id}/") + relation;
        route.path_param_arg = "id";
        route.command = "visitor.related";
        route.sort_allowlist = {};
        route.filters = {};
        route.accepts_time_range = false;
        route.identity = true;
        route.identity_target_type = "visitor";
        // The relation is a constant per declared route, never a captured
        // variable (ADR 0004 §7): an unknown relation matches no route → 404.
        route.constant_args = {
            {"relation", std::string("\"") + relation + "\""}};
        routes.push_back(std::move(route));
    }
    return routes;
}

AdminListRoute fingerprintsListRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/fingerprints";
    route.command = "fingerprint.list";
    route.sort_allowlist = {"last_seen_at",
                            "first_seen_at",
                            "redirect_count",
                            "current_risk_score",
                            "confidence"};
    route.filters = {
        {"provider", "provider", false},
        {"risk_level", "risk_level", false},
    };
    route.accepts_time_range = false;
    route.identity = true;
    route.identity_target_type = "fingerprint";
    return route;
}

AdminObjectRoute fingerprintDetailRoute()
{
    AdminObjectRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/fingerprints/{id}";
    route.path_param_arg = "id";
    route.command = "fingerprint.get";
    route.filters = {};
    route.accepts_time_range = false;
    route.identity = true;
    route.identity_target_type = "fingerprint";
    return route;
}

std::vector<AdminListRoute> fingerprintRelatedRoutes()
{
    std::vector<AdminListRoute> routes;
    for (const char* relation : {"events", "ips", "regenerations"}) {
        AdminListRoute route;
        route.method = boost::beast::http::verb::get;
        route.path = std::string("/admin/api/v1/fingerprints/{id}/") + relation;
        route.path_param_arg = "id";
        route.command = "fingerprint.related";
        route.sort_allowlist = {};
        route.filters = {};
        route.accepts_time_range = false;
        route.identity = true;
        route.identity_target_type = "fingerprint";
        route.constant_args = {
            {"relation", std::string("\"") + relation + "\""}};
        routes.push_back(std::move(route));
    }
    return routes;
}

AdminListRoute ipsListRoute()
{
    AdminListRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/ips";
    route.command = "ip.list";
    route.sort_allowlist = {"last_seen_at",
                            "first_seen_at",
                            "redirect_count",
                            "current_risk_score"};
    route.filters = {
        {"risk_level", "risk_level", false},
    };
    route.accepts_time_range = false;
    route.identity = true;
    route.identity_target_type = "ip";
    return route;
}

AdminObjectRoute ipDetailRoute()
{
    AdminObjectRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/ips/{id}";
    route.path_param_arg = "id";
    route.command = "ip.get";
    route.filters = {};
    route.accepts_time_range = false;
    route.identity = true;
    route.identity_target_type = "ip";
    return route;
}

std::vector<AdminListRoute> ipRelatedRoutes()
{
    std::vector<AdminListRoute> routes;
    for (const char* relation : {"events", "fingerprints", "visitors"}) {
        AdminListRoute route;
        route.method = boost::beast::http::verb::get;
        route.path = std::string("/admin/api/v1/ips/{id}/") + relation;
        route.path_param_arg = "id";
        route.command = "ip.related";
        route.sort_allowlist = {};
        route.filters = {};
        route.accepts_time_range = false;
        route.identity = true;
        route.identity_target_type = "ip";
        route.constant_args = {
            {"relation", std::string("\"") + relation + "\""}};
        routes.push_back(std::move(route));
    }
    return routes;
}

AdminJobRoute exportAnalyticsJobRoute()
{
    AdminJobRoute route;
    route.method = boost::beast::http::verb::post;
    route.path = "/admin/api/v1/exports/analytics";
    route.command = "export.analytics";
    route.required_permission = commands::Permission::read;
    return route;
}

AdminJobRoute exportUrlPairsJobRoute()
{
    AdminJobRoute route;
    route.method = boost::beast::http::verb::post;
    route.path = "/admin/api/v1/exports/url-pairs";
    route.command = "link.export";
    route.required_permission = commands::Permission::read;
    return route;
}

AdminJobRoute exportRedirectEventsJobRoute()
{
    AdminJobRoute route;
    route.method = boost::beast::http::verb::post;
    route.path = "/admin/api/v1/exports/redirect-events";
    route.command = "export.events";
    // Raw-event results are Admin-only end to end: the retrieval re-check (D3)
    // requires `write`, matching the command's `permission_for` raise on
    // create.
    route.required_permission = commands::Permission::write;
    return route;
}

AdminObjectRoute settingsObjectRoute()
{
    AdminObjectRoute route;
    route.method = boost::beast::http::verb::get;
    route.path = "/admin/api/v1/settings";
    route.command = "system.info";
    route.filters = {};
    route.accepts_time_range = false;
    return route;
}

}  // namespace admin
}  // namespace url_shortener
