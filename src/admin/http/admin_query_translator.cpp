#include "url_shortener/admin/http/admin_query_translator.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../query/admin_query_internal.hpp"
#include "url_shortener/admin/query/sort_spec.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/commands/json_scan.hpp"
#include "url_shortener/http/request_handlers.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

using internal::invalid;
using internal::parse_nonneg_int;

/**
 * @brief Accumulates the at-most-one value supplied for one fold group (the set
 * of filters mapping to a single command arg).
 */
struct FoldGroup
{
    ///< Number of supplied filters that target this arg; `> 1` is a conflict.
    int sources = 0;

    ///< The single supplied value, meaningful only when @ref sources == 1.
    std::string value;
};

}  // namespace

bool AdminQueryTranslator::toListArgs(const AdminListRoute& route,
                                      const PageRequest& page,
                                      const AdminFilter& filter,
                                      const TimeRange& time_range,
                                      const http::BeastRequest& req,
                                      const ServerConfig& config,
                                      bool is_tls,
                                      commands::args_builder* out,
                                      http::BeastResponse* error) const
{
    // sort_by -> sort (allowlist-validated), sort_direction -> order.
    if (page.sort.present) {
        if (!isAllowedSortField(route.sort_allowlist, page.sort.field)) {
            *error = invalid(req, config, is_tls, "invalid sort_by");
            return false;
        }
        out->add_string("sort", page.sort.field);
        out->add_string("order", page.sort.ascending ? "asc" : "desc");
    }

    // offset = (page - 1) * page_size, overflow-guarded against the command's
    // offset cap BEFORE the multiply (page/page_size are already bounded, but a
    // huge page would still overflow a 64-bit product without this guard).
    const long long max_offset =
        static_cast<long long>(app::link_list_max_offset);
    if (page.page_size > 0
        && (page.page - 1) > max_offset / page.page_size)
    {
        *error = invalid(req, config, is_tls, "page is out of range");
        return false;
    }
    const long long offset = (page.page - 1) * page.page_size;
    out->add_raw("offset", std::to_string(offset));
    out->add_raw("limit", std::to_string(page.page_size));

    // Forward each of the route's declared filters under its mapped arg. A
    // non-fold filter maps one-to-one; fold filters sharing one arg are
    // mutually exclusive and resolved after the scan (the fold rule is route
    // configuration, not adapter code).
    std::vector<std::pair<std::string, FoldGroup>> folds;
    const auto fold_for = [&folds](const std::string& arg) -> FoldGroup& {
        for (auto& entry : folds) {
            if (entry.first == arg) {
                return entry.second;
            }
        }
        folds.emplace_back(arg, FoldGroup {});
        return folds.back().second;
    };

    for (const AdminListFilter& mapping : route.filters) {
        const std::optional<std::string>* value =
            adminFilterValue(filter, mapping.param);
        if (value == nullptr || !value->has_value()) {
            continue;
        }
        if (mapping.fold) {
            FoldGroup& group = fold_for(mapping.arg);
            ++group.sources;
            group.value = **value;
        }
        else {
            out->add_string(mapping.arg, **value);
        }
    }

    for (const auto& entry : folds) {
        if (entry.second.sources > 1) {
            *error = invalid(req, config, is_tls,
                             entry.first
                                 + " has mutually exclusive filter sources");
            return false;
        }
        if (entry.second.sources == 1) {
            out->add_string(entry.first, entry.second.value);
        }
    }

    // Time range (only when the route accepts it): from/to are forwarded as
    // integers, bucket/timezone as strings, under the route's mapped arg names.
    if (route.accepts_time_range) {
        if (time_range.present) {
            out->add_raw(route.from_arg, std::to_string(time_range.from));
            out->add_raw(route.to_arg, std::to_string(time_range.to));
        }
        if (!time_range.bucket.empty()) {
            out->add_string(route.bucket_arg, time_range.bucket);
        }
        if (!time_range.timezone.empty()) {
            out->add_string(route.timezone_arg, time_range.timezone);
        }
    }

    return true;
}

PageResponse AdminQueryTranslator::fromListResult(const std::string& result_json,
                                                  bool* ok) const
{
    PageResponse out;
    *ok = false;

    // The result is trusted (produced by the list handler), so it is scanned
    // under the looser trusted-result limits, not the request-envelope caps — a
    // full 500-item page is far larger than any request.
    const commands::scan_result scanned =
        commands::scan_object(result_json, commands::k_result_scan_limits);
    if (!scanned.ok) {
        return out;
    }

    const commands::json_member* items =
        commands::find_member(scanned.members, "items");
    const commands::json_member* total =
        commands::find_member(scanned.members, "total");
    if (items == nullptr || items->kind != commands::json_kind::array) {
        return out;
    }
    // `total` must be a non-negative integer token (no sign, no fraction, no
    // exponent, bounded digits) so `std::stoll` can never throw and a hostile
    // handler value cannot slip through (review follow-up item 4).
    if (total == nullptr || total->kind != commands::json_kind::number) {
        return out;
    }
    const std::optional<long long> total_value = parse_nonneg_int(total->raw);
    if (!total_value.has_value()) {
        return out;
    }

    out.items_json = items->raw;  // verbatim array text, brackets included
    out.total = *total_value;

    // Optional top-level `truncated` (Task 04.0/02): carried through for
    // `analytics.link_referrers`; absent for other list routes.
    if (const commands::json_member* trunc =
            commands::find_member(scanned.members, "truncated"))
    {
        if (trunc->kind == commands::json_kind::boolean) {
            out.truncated = (trunc->raw == "true");
        }
    }

    // Optional top-level `tracking.available` (Task 04.0/02 ruling a): carried
    // through verbatim for the analytics list routes whose command emits it
    // (`analytics.links`, `analytics.link_visitors`); absent for url-pairs etc.
    if (const commands::json_member* tracking =
            commands::find_member(scanned.members, "tracking"))
    {
        if (tracking->kind == commands::json_kind::object) {
            const commands::scan_result inner = commands::scan_object(
                tracking->raw, commands::k_result_scan_limits);
            if (inner.ok) {
                if (const commands::json_member* available =
                        commands::find_member(inner.members, "available"))
                {
                    if (available->kind == commands::json_kind::boolean) {
                        out.tracking_available = (available->raw == "true");
                    }
                }
            }
        }
    }

    *ok = true;
    return out;
}

}  // namespace admin
}  // namespace url_shortener
