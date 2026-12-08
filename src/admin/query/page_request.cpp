#include <optional>
#include <string>

#include "url_shortener/admin/query/page_request.hpp"

#include "admin_query_internal.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

using internal::find_param;
using internal::invalid;
using internal::parse_nonneg_int;

}  // namespace

bool PageRequest::parse(const std::vector<http::query_param>& params,
                        const http::BeastRequest& req,
                        const ServerConfig& config,
                        bool is_tls,
                        PageRequest* out,
                        http::BeastResponse* error)
{
    PageRequest parsed;

    // page: 1-based, integer >= 1. A missing value keeps the default of 1.
    if (const std::optional<std::string> raw = find_param(params, "page")) {
        const std::optional<long long> value = parse_nonneg_int(*raw);
        if (!value.has_value() || *value < 1) {
            *error =
                invalid(req, config, is_tls, "page must be an integer >= 1");
            return false;
        }
        parsed.page = *value;
    }

    // page_size: 1..500; a value above 500 is CAPPED (ruling), below 1
    // rejected.
    if (const std::optional<std::string> raw = find_param(params, "page_size"))
    {
        const std::optional<long long> value = parse_nonneg_int(*raw);
        if (!value.has_value() || *value < 1) {
            *error = invalid(
                req, config, is_tls, "page_size must be an integer >= 1");
            return false;
        }
        parsed.page_size =
            (*value > k_admin_max_page_size) ? k_admin_max_page_size : *value;
    }

    // sort_by + sort_direction: supplied both or neither (wire format). The
    // field token itself is allowlist-validated later by the translator.
    const std::optional<std::string> sort_by = find_param(params, "sort_by");
    const std::optional<std::string> sort_dir =
        find_param(params, "sort_direction");
    if (sort_by.has_value() != sort_dir.has_value()) {
        *error =
            invalid(req,
                    config,
                    is_tls,
                    "sort_by and sort_direction must be supplied together");
        return false;
    }
    if (sort_by.has_value()) {
        if (*sort_dir != "asc" && *sort_dir != "desc") {
            *error = invalid(
                req, config, is_tls, "sort_direction must be asc or desc");
            return false;
        }
        parsed.sort.present = true;
        parsed.sort.field = *sort_by;
        parsed.sort.ascending = (*sort_dir == "asc");
    }

    *out = std::move(parsed);
    return true;
}

}  // namespace admin
}  // namespace url_shortener
