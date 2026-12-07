#include <url_shortener/http/handlers/command_handlers.hpp>
#include <url_shortener/http/handlers/compatibility_handlers.hpp>
#include <url_shortener/http/handlers/fallback_handlers.hpp>
#include <url_shortener/http/handlers/link_handlers.hpp>
#include <url_shortener/http/handlers/observability_handlers.hpp>
#include <url_shortener/http/handlers/redirect_handlers.hpp>
#include <url_shortener/http/request_handlers.hpp>
#include <url_shortener/http/router_builder.hpp>
#include <url_shortener/tracking/tracking_handlers.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>

namespace url_shortener
{
namespace http
{

namespace
{

namespace bhttp = boost::beast::http;

ErrorHandlerFn applicationErrorHandler()
{
    return [](const BeastRequest& req,
              const ::ServerConfig& config,
              const bool is_tls,
              const unsigned status,
              const std::string& code,
              const std::string& message)
    {
        return url_shortener::makeApiErrorResponse(
            req, config, is_tls, status, code, message);
    };
}

}  // namespace

Router RouterBuilder::buildApplicationRouter(
    tracking::TrackingIngestService* tracking_service)
{
    Router router {applicationErrorHandler()};

    router.add(bhttp::verb::get, "/healthz", "healthz", handleHealthz);
    router.add(bhttp::verb::get, "/readyz", "readyz", handleReadyz);
    router.add(bhttp::verb::get, "/metrics", "metrics", handleMetrics);

    router.add(bhttp::verb::get, "/api/v1/links", "api_links", handleListLinks);
    router.add(bhttp::verb::get,
               "/api/v1/links/id/{id}",
               "api_links",
               handleGetLinkById);
    router.add(bhttp::verb::get,
               "/api/v1/links/{slug}/preview",
               "api_links",
               handlePreviewLink);
    router.add(bhttp::verb::get,
               "/api/v1/links/{slug}/qr",
               "api_links",
               handlePlaceholderFeature);
    router.add(bhttp::verb::get,
               "/api/v1/links/{slug}/routing",
               "api_links",
               handlePlaceholderFeature);
    router.add(bhttp::verb::get,
               "/api/v1/links/{slug}/stats",
               "api_links",
               handleLinkStats);
    router.add(bhttp::verb::post,
               "/api/v1/links/{slug}/enable",
               "api_links",
               handleEnableLink);
    router.add(bhttp::verb::post,
               "/api/v1/links/{slug}/disable",
               "api_links",
               handleDisableLink);
    router.add(bhttp::verb::post,
               "/api/v1/links/{slug}/restore",
               "api_links",
               handleRestoreLink);
    router.add(bhttp::verb::get,
               "/api/v1/links/{slug}",
               "api_links",
               handleGetLinkBySlug);
    router.add(bhttp::verb::patch,
               "/api/v1/links/{slug}",
               "api_links",
               handlePatchLink);
    router.add(bhttp::verb::delete_,
               "/api/v1/links/{slug}",
               "api_links",
               handleDeleteLink);
    router.add(
        bhttp::verb::post, "/api/v1/links", "api_links", handleCreateLink);

    router.add(bhttp::verb::get,
               "/api/v1/commands",
               "api_commands",
               handleListCommands);
    router.add(bhttp::verb::post,
               "/api/v1/commands",
               "api_commands",
               handleExecuteCommand);

    router.add(
        bhttp::verb::get, "/api/v1/jobs", "api_commands", handleListJobs);
    router.add(
        bhttp::verb::get, "/api/v1/jobs/{id}", "api_commands", handleGetJob);
    router.add(bhttp::verb::post,
               "/api/v1/jobs/{id}/cancel",
               "api_commands",
               handleCancelJob);

    router.add(bhttp::verb::post,
               "/api/v1/short-urls",
               "api_links",
               handleCompatCreateLink);
    router.add(bhttp::verb::get,
               "/api/v1/short-urls/{slug}",
               "api_links",
               handleCompatGetLinkBySlug);

    router.add(bhttp::verb::get,
               "/r/{slug}",
               "redirect_prefixed",
               handlePrefixedRedirect);
    router.add(
        bhttp::verb::get, "/{slug}", "redirect_root", handleRootRedirect);

    // Public tracking ingest (ADR 0004 §10; Task 06.0 subtask 03): registered
    // after redirects/observability as their own resource family, and ONLY when
    // the write pipeline was constructed (tracking enabled + admin + usable
    // salt). When tracking is off the service is null and these routes are not
    // registered, so a tracking POST answers exactly like an unmatched route
    // (req 1 / T-217). The handlers never resolve a slug or touch a database on
    // the request thread.
    if (tracking_service != nullptr) {
        router.add(bhttp::verb::post,
                   "/api/v1/tracking/fingerprint",
                   "api_tracking",
                   tracking::make_fingerprint_handler(*tracking_service));
        router.add(bhttp::verb::post,
                   "/api/v1/tracking/redirect-beacon",
                   "api_tracking",
                   tracking::make_beacon_handler(*tracking_service));
    }

    router.add(
        bhttp::verb::get, "/{path}", "redirect_root", handleFallbackUriStore);
    router.add(
        bhttp::verb::post, "/{path}", "redirect_root", handleFallbackUriStore);
    router.add(bhttp::verb::delete_,
               "/{path}",
               "redirect_root",
               handleFallbackUriStore);
    router.add(bhttp::verb::get, "/", "app", handleFallbackUriStore);
    router.add(bhttp::verb::post, "/", "app", handleFallbackUriStore);
    router.add(bhttp::verb::delete_, "/", "app", handleFallbackUriStore);

    return router;
}

}  // namespace http
}  // namespace url_shortener
