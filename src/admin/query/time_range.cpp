#include <optional>
#include <string>

#include "url_shortener/admin/query/time_range.hpp"

#include "admin_query_internal.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

using internal::find_param;
using internal::invalid;

// Epoch seconds share the shared non-negative integer grammar
// (`^[0-9]{1,18}$`).
using internal::parse_nonneg_int;

}  // namespace

bool isValidTimezoneName(const std::string& name)
{
    if (name.empty() || name.size() > 64) {
        return false;
    }
    if (name.front() == '/' || name.back() == '/') {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
            || (c >= '0' && c <= '9') || c == '_' || c == '+' || c == '-'
            || c == '/';
        if (!ok) {
            // Rejects control bytes, whitespace, '.', and every other byte, so
            // a `..` traversal segment can never appear.
            return false;
        }
    }
    return true;
}

bool TimeRange::parse(const std::vector<http::query_param>& params,
                      const http::BeastRequest& req,
                      const ServerConfig& config,
                      bool is_tls,
                      TimeRange* out,
                      http::BeastResponse* error)
{
    TimeRange parsed;

    const std::optional<std::string> from_raw = find_param(params, "from");
    const std::optional<std::string> to_raw = find_param(params, "to");
    if (from_raw.has_value() != to_raw.has_value()) {
        *error = invalid(
            req, config, is_tls, "from and to must be supplied together");
        return false;
    }
    if (from_raw.has_value()) {
        const std::optional<long long> from = parse_nonneg_int(*from_raw);
        const std::optional<long long> to = parse_nonneg_int(*to_raw);
        if (!from.has_value() || !to.has_value()) {
            *error = invalid(
                req, config, is_tls, "from and to must be epoch seconds");
            return false;
        }
        // Reject far-future epochs (Task 03.0 review item 2) so the service's
        // inclusive-to-exclusive `to + 1` conversion and span arithmetic stay
        // far from `long long` overflow. Checked before the ordering/span
        // checks so no later path computes `to + 1` on an unbounded value.
        if (*from > k_admin_max_epoch_seconds
            || *to > k_admin_max_epoch_seconds)
        {
            *error = invalid(req,
                             config,
                             is_tls,
                             "from and to must not exceed the maximum epoch");
            return false;
        }
        if (*from > *to) {
            *error = invalid(req, config, is_tls, "from must not be after to");
            return false;
        }
        if (*to - *from > k_admin_max_range_seconds) {
            *error =
                invalid(req, config, is_tls, "range must not exceed 366 days");
            return false;
        }
        parsed.from = *from;
        parsed.to = *to;
        parsed.present = true;
    }

    if (const std::optional<std::string> bucket = find_param(params, "bucket"))
    {
        if (*bucket != "hour" && *bucket != "day" && *bucket != "week") {
            *error = invalid(
                req, config, is_tls, "bucket must be hour, day or week");
            return false;
        }
        parsed.bucket = *bucket;
    }

    if (const std::optional<std::string> tz = find_param(params, "timezone")) {
        if (!isValidTimezoneName(*tz)) {
            *error =
                invalid(req, config, is_tls, "timezone is not a valid name");
            return false;
        }
        parsed.timezone = *tz;
    }

    *out = std::move(parsed);
    return true;
}

}  // namespace admin
}  // namespace url_shortener
