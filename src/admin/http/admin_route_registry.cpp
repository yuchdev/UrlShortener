#include "url_shortener/admin/http/admin_route_registry.hpp"

namespace url_shortener
{
namespace admin
{

std::vector<AdminRouteEntry> AdminRouteRegistry::routes()
{
    // First-match order (ADR 0004 §1): auth transport endpoints, then the
    // generic command adapters (the URL-pair list route is wired in 02.0; later
    // tasks append their routes here), then the static SPA, then the terminal
    // catch-all. The public RouteRegistry carries none of these.
    return {
        {"POST", "/admin/api/v1/auth/login", "admin_auth_login"},
        {"POST", "/admin/api/v1/auth/logout", "admin_auth_logout"},
        {"GET", "/admin/api/v1/auth/me", "admin_auth_me"},
        {"GET", "/admin/api/v1/url-pairs", "admin_url_pairs_list"},
        {"GET", "/admin/api/v1/url-pairs/{slug}", "admin_url_pairs_detail"},
        {"PATCH", "/admin/api/v1/url-pairs/{slug}", "admin_url_pairs_update"},
        {"GET", "/admin/api/v1/analytics/overview", "admin_analytics_overview"},
        {"GET", "/admin/api/v1/analytics/links", "admin_analytics_links"},
        {"GET", "/admin/api/v1/analytics/links/{slug}", "admin_analytics_link"},
        {"GET",
         "/admin/api/v1/analytics/links/{slug}/timeseries",
         "admin_analytics_link_timeseries"},
        {"GET",
         "/admin/api/v1/analytics/links/{slug}/referrers",
         "admin_analytics_link_referrers"},
        {"GET",
         "/admin/api/v1/analytics/links/{slug}/visitors",
         "admin_analytics_link_visitors"},
        {"GET",
         "/admin/api/v1/analytics/links/{slug}/events",
         "admin_analytics_link_events"},
        {"GET", "/admin/api/v1/console-users", "admin_console_users_list"},
        {"POST", "/admin/api/v1/console-users", "admin_console_users_create"},
        {"PATCH",
         "/admin/api/v1/console-users/{username}",
         "admin_console_users_set_role"},
        {"POST",
         "/admin/api/v1/console-users/{username}/reset-password",
         "admin_console_users_reset_password"},
        {"POST",
         "/admin/api/v1/console-users/{username}/disable",
         "admin_console_users_disable"},
        {"POST",
         "/admin/api/v1/console-users/{username}/enable",
         "admin_console_users_enable"},
        {"GET", "/admin/api/v1/audit-log", "admin_audit_log_list"},
        // Export surface + Settings (Task 08.0 subtask 02; ADR 0004 §6/§9). The
        // three `POST /exports/{kind}` submit routes (job routes), the D3-gated
        // `GET /exports/{id}` result read (handled directly in dispatch, no
        // route factory), and the read-only `GET /settings` (`system.info`).
        // These are registered by AdminCommandEndpoints; a drift test
        // (admin__91) compares the declarative route factories against this
        // metadata.
        {"POST", "/admin/api/v1/exports/analytics", "admin_export_analytics"},
        {"POST", "/admin/api/v1/exports/url-pairs", "admin_export_url_pairs"},
        {"POST",
         "/admin/api/v1/exports/redirect-events",
         "admin_export_redirect_events"},
        {"GET", "/admin/api/v1/exports/{id}", "admin_export_result"},
        {"GET", "/admin/api/v1/settings", "admin_settings"},
        // Identity explorer (Task 05.0, Admin-only; `{id}` token kind).
        {"GET", "/admin/api/v1/visitor-profiles", "admin_visitor_list"},
        {"GET", "/admin/api/v1/visitor-profiles/{id}", "admin_visitor_detail"},
        {"GET",
         "/admin/api/v1/visitor-profiles/{id}/events",
         "admin_visitor_related_events"},
        {"GET",
         "/admin/api/v1/visitor-profiles/{id}/fingerprints",
         "admin_visitor_related_fingerprints"},
        {"GET",
         "/admin/api/v1/visitor-profiles/{id}/ips",
         "admin_visitor_related_ips"},
        // Fingerprint explorer (Task 05.0 subtask 02, Admin-only; `{id}`
        // token).
        {"GET", "/admin/api/v1/fingerprints", "admin_fingerprint_list"},
        {"GET", "/admin/api/v1/fingerprints/{id}", "admin_fingerprint_detail"},
        {"GET",
         "/admin/api/v1/fingerprints/{id}/events",
         "admin_fingerprint_related_events"},
        {"GET",
         "/admin/api/v1/fingerprints/{id}/ips",
         "admin_fingerprint_related_ips"},
        {"GET",
         "/admin/api/v1/fingerprints/{id}/regenerations",
         "admin_fingerprint_related_regenerations"},
        // IP explorer (Task 05.0 subtask 02, Admin-only; `{id}` token).
        {"GET", "/admin/api/v1/ips", "admin_ip_list"},
        {"GET", "/admin/api/v1/ips/{id}", "admin_ip_detail"},
        {"GET", "/admin/api/v1/ips/{id}/events", "admin_ip_related_events"},
        {"GET",
         "/admin/api/v1/ips/{id}/fingerprints",
         "admin_ip_related_fingerprints"},
        {"GET", "/admin/api/v1/ips/{id}/visitors", "admin_ip_related_visitors"},
        {"GET", "/admin/assets/{path}", "admin_assets"},
        {"GET", "/admin", "admin_index"},
        {"GET", "/admin/{path}", "admin_spa"},
    };
}

}  // namespace admin
}  // namespace url_shortener
