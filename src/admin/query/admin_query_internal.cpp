#include "admin_query_internal.hpp"

#include "url_shortener/core/http_status.hpp"
#include "url_shortener/http/request_handlers.hpp"

namespace url_shortener
{
namespace admin
{
namespace internal
{

std::optional<std::string> find_param(
    const std::vector<http::query_param>& params, const std::string& name)
{
    for (const http::query_param& param : params) {
        if (param.name == name) {
            return param.value;
        }
    }
    return std::nullopt;
}

http::BeastResponse invalid(const http::BeastRequest& req,
                            const ServerConfig& config,
                            bool is_tls,
                            const std::string& message)
{
    return url_shortener::makeApiErrorResponse(
        req, config, is_tls, toUnsigned(boost::beast::http::status::bad_request), "invalid_request", message);
}

std::optional<long long> parse_nonneg_int(const std::string& value)
{
    if (value.empty() || value.size() > 18) {
        return std::nullopt;
    }
    for (const char c : value) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
    }
    return std::stoll(value);
}

}  // namespace internal
}  // namespace admin
}  // namespace url_shortener
