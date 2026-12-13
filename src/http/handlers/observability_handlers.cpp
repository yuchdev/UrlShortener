#include <url_shortener/http/handlers/observability_handlers.hpp>

#include <url_shortener/core/http_status.hpp>
#include <url_shortener/http/request_handlers.hpp>

namespace url_shortener {
namespace http {

BeastResponse handleHealthz(
    const BeastRequest& req,
    const ::ServerConfig& config,
    const bool is_tls,
    const RouteContext& context)
{
    (void)context;
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(boost::beast::http::status::ok), "ok\n", "text/plain");
}

BeastResponse handleReadyz(
    const BeastRequest& req,
    const ::ServerConfig& config,
    const bool is_tls,
    const RouteContext& context)
{
    (void)context;
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(boost::beast::http::status::ok), "ok\n", "text/plain");
}

BeastResponse handleMetrics(
    const BeastRequest& req,
    const ::ServerConfig& config,
    const bool is_tls,
    const RouteContext& context)
{
    (void)context;
    return url_shortener::makeResponse(
        req, config, is_tls, toUnsigned(boost::beast::http::status::ok), url_shortener::renderMetrics(), "text/plain");
}

} // namespace http
} // namespace url_shortener
