#include <optional>
#include <string>
#include <vector>

#include "url_shortener/admin/commands/analytics_commands.hpp"

#include "url_shortener/admin/service/admin_analytics_service.hpp"
#include "url_shortener/analytics/aggregate_query.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/browse_commands.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/core/utils.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

using commands::ArgSpec;
using commands::ArgType;

///< Byte cap on the `slug`/`link_id` filters (same id grammar as `link.*`).
constexpr std::size_t k_id_max_length = 64;

/**
 * @brief Builds the `analytics.overview` argument schema (ADR 0004 §6).
 * @return The ordered @ref ArgSpec list: `from?`,`to?` (non-negative integers),
 * `bucket?` (`hour`/`day`/`week`, default `day`), `slug?`, `link_id?`.
 */
std::vector<ArgSpec> make_overview_args()
{
    ArgSpec from;
    from.name = "from";
    from.type = ArgType::integer;
    from.min = 0;
    from.doc = "Inclusive window start, UTC epoch seconds (with `to`).";

    ArgSpec to;
    to.name = "to";
    to.type = ArgType::integer;
    to.min = 0;
    to.doc = "Inclusive window end, UTC epoch seconds (with `from`).";

    ArgSpec bucket;
    bucket.name = "bucket";
    bucket.type = ArgType::enumeration;
    bucket.enum_values = {"hour", "day", "week"};
    bucket.default_value = "\"day\"";
    bucket.doc = "Series bucket granularity; defaults to day.";

    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.max_length = k_id_max_length;
    slug.doc = "Restrict the overview to one slug (slug grammar).";

    ArgSpec link_id;
    link_id.name = "link_id";
    link_id.type = ArgType::string;
    link_id.max_length = k_id_max_length;
    link_id.doc = "Restrict the overview to one link id (slug/id grammar).";

    return {std::move(from),
            std::move(to),
            std::move(bucket),
            std::move(slug),
            std::move(link_id)};
}

/**
 * @brief Maps a validated `bucket` token to its `analytics::AggregateBucket`.
 * @param value One of `hour`/`day`/`week` (enum-validated before the handler).
 * @return The matching bucket; `day` for any unexpected value.
 */
analytics::AggregateBucket bucket_of(const std::string& value)
{
    if (value == "hour") {
        return analytics::AggregateBucket::hour;
    }
    if (value == "week") {
        return analytics::AggregateBucket::week;
    }
    return analytics::AggregateBucket::day;
}

/**
 * @brief Handler for `analytics.overview`: decode args, validate the
 * slug/link_id grammar, compute, serialize.
 * @param service The analytics service.
 * @param args The validated argument view.
 * @return A success result carrying the serialized overview; `invalid_field`
 * for a `slug`/`link_id` that fails the slug/id grammar or a bad range;
 * `storage_failure` for a backing-store failure.
 */
commands::CommandResult handle_overview(AdminAnalyticsService& service,
                                        const commands::ArgsView& args)
{
    AnalyticsOverviewQuery query;
    if (const std::optional<long long> from = args.get_int("from")) {
        query.from = *from;
    }
    if (const std::optional<long long> to = args.get_int("to")) {
        query.to = *to;
    }
    if (const std::optional<std::string> bucket = args.get_string("bucket")) {
        query.bucket = bucket_of(*bucket);
    }
    if (const std::optional<std::string> slug = args.get_string("slug")) {
        query.slug = *slug;
    }
    if (const std::optional<std::string> link_id = args.get_string("link_id")) {
        query.link_id = *link_id;
    }

    commands::CommandResult out;
    // Validate the `slug`/`link_id` filters against the project's real slug/id
    // grammar (`isValidSlug`, `^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$` — the same
    // grammar generated link ids satisfy), not loose <=64-byte free text
    // (security T-155). A well-formed but non-existent value is NOT an error:
    // it flows through to the service and yields the 200 zero-state. Detail is
    // the fixed, value-free field name (contract C6).
    if (!query.slug.empty() && !url_shortener::isValidSlug(query.slug)) {
        out.error = commands::make_error(
            commands::CommandErrorCode::invalid_field, "slug");
        return out;
    }
    if (!query.link_id.empty() && !url_shortener::isValidSlug(query.link_id)) {
        out.error = commands::make_error(
            commands::CommandErrorCode::invalid_field, "link_id");
        return out;
    }

    AnalyticsOverviewResult result;
    std::string error;
    switch (service.overview(query, &result, &error)) {
        case AnalyticsOverviewStatus::ok:
            out.result_json = AdminAnalyticsService::serialize(result);
            return out;
        case AnalyticsOverviewStatus::invalid_range:
            // Value-free detail (contract C6): a fixed reason, never an epoch.
            out.error = commands::make_error(
                commands::CommandErrorCode::invalid_field, "range");
            return out;
        case AnalyticsOverviewStatus::repository_error:
            break;
    }
    out.error = commands::make_error(
        commands::CommandErrorCode::storage_failure, "analytics read failed");
    return out;
}

/**
 * @brief Maps a per-link read outcome + JSON onto a command result.
 * @param status The service outcome.
 * @param json The serialized result (consumed only on `ok`).
 * @return An `ok` result carrying @p json, or the mapped command error
 * (`invalid_field`/`not_found`/`storage_failure`) with a value-free detail.
 */
commands::CommandResult result_from(AdminLinkReadStatus status,
                                    std::string json)
{
    commands::CommandResult out;
    switch (status) {
        case AdminLinkReadStatus::ok:
            out.result_json = std::move(json);
            return out;
        case AdminLinkReadStatus::invalid_range:
            out.error = commands::make_error(
                commands::CommandErrorCode::invalid_field, "range");
            return out;
        case AdminLinkReadStatus::not_found:
            out.error = commands::make_error(
                commands::CommandErrorCode::not_found, "link not found");
            return out;
        case AdminLinkReadStatus::repository_error:
            break;
    }
    out.error = commands::make_error(
        commands::CommandErrorCode::storage_failure, "analytics read failed");
    return out;
}

/**
 * @brief Validates a required `slug` arg against the real slug grammar.
 * @param args The validated argument view.
 * @param[out] slug Receives the slug on success.
 * @param[out] err Receives an `invalid_field`/`missing` command result on
 * failure.
 * @return `true` when @p slug is a valid slug; `false` with @p err set.
 */
bool require_slug(const commands::ArgsView& args,
                  std::string* slug,
                  commands::CommandResult* err)
{
    const std::optional<std::string> value = args.get_string("slug");
    if (!value.has_value() || value->empty()) {
        err->error = commands::make_error(
            commands::CommandErrorCode::invalid_field, "slug");
        return false;
    }
    if (!url_shortener::isValidSlug(*value)) {
        err->error = commands::make_error(
            commands::CommandErrorCode::invalid_field, "slug");
        return false;
    }
    *slug = *value;
    return true;
}

///< A reusable `slug` ArgSpec (required; slug/id grammar re-checked by the
///< handler).
ArgSpec slug_arg()
{
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.required = true;
    slug.max_length = k_id_max_length;
    slug.doc = "The exact slug to read (slug grammar).";
    return slug;
}

///< A reusable inclusive `from` ArgSpec (UTC epoch seconds).
ArgSpec from_arg()
{
    ArgSpec from;
    from.name = "from";
    from.type = ArgType::integer;
    from.min = 0;
    from.doc = "Inclusive window start, UTC epoch seconds (with `to`).";
    return from;
}

///< A reusable inclusive `to` ArgSpec (UTC epoch seconds).
ArgSpec to_arg()
{
    ArgSpec to;
    to.name = "to";
    to.type = ArgType::integer;
    to.min = 0;
    to.doc = "Inclusive window end, UTC epoch seconds (with `from`).";
    return to;
}

///< A reusable `offset` ArgSpec (paging).
ArgSpec offset_arg()
{
    ArgSpec offset;
    offset.name = "offset";
    offset.type = ArgType::integer;
    offset.min = 0;
    offset.max = 1'000'000;
    offset.default_value = "0";
    offset.doc = "Paging offset.";
    return offset;
}

///< A reusable `limit` ArgSpec (paging; 1..500).
ArgSpec limit_arg()
{
    ArgSpec limit;
    limit.name = "limit";
    limit.type = ArgType::integer;
    limit.min = 1;
    limit.max = 500;
    limit.default_value = "50";
    limit.doc = "Paging limit (1..500).";
    return limit;
}

/**
 * @brief Reads an optional paging offset/limit from the args (defaults 0/50).
 */
void read_paging(const commands::ArgsView& args,
                 std::size_t* offset,
                 std::size_t* limit)
{
    *offset = 0;
    *limit = 50;
    if (const std::optional<long long> o = args.get_int("offset")) {
        *offset = static_cast<std::size_t>(*o < 0 ? 0 : *o);
    }
    if (const std::optional<long long> l = args.get_int("limit")) {
        *limit = static_cast<std::size_t>(*l < 1 ? 1 : *l);
    }
}

/**
 * @brief Reads optional `from`/`to` epoch args into a query pair.
 */
void read_range(const commands::ArgsView& args,
                std::optional<long long>* from,
                std::optional<long long>* to)
{
    if (const std::optional<long long> f = args.get_int("from")) {
        *from = *f;
    }
    if (const std::optional<long long> t = args.get_int("to")) {
        *to = *t;
    }
}

/**
 * @brief Handler for `analytics.links`.
 */
commands::CommandResult handle_links(AdminAnalyticsService& service,
                                     const commands::ArgsView& args)
{
    AdminLinksListQuery query;
    read_range(args, &query.from, &query.to);
    if (const std::optional<std::string> status = args.get_string("status")) {
        query.status = *status;
    }
    if (const std::optional<std::string> q = args.get_string("q")) {
        query.q = *q;
    }
    if (const std::optional<std::string> tag = args.get_string("tag")) {
        query.tag = *tag;
    }
    if (const std::optional<std::string> campaign = args.get_string("campaign"))
    {
        query.campaign = *campaign;
    }
    if (const std::optional<std::string> sort = args.get_string("sort")) {
        query.sort = *sort;
    }
    if (const std::optional<std::string> order = args.get_string("order")) {
        query.descending = (*order != "asc");
    }
    std::size_t offset = 0;
    std::size_t limit = 50;
    read_paging(args, &offset, &limit);
    query.offset = offset;
    query.limit = limit;

    std::string json;
    std::string error;
    const auto status = service.linksList(query, &json, &error);
    return result_from(status, std::move(json));
}

/**
 * @brief Handler for `analytics.link`.
 */
commands::CommandResult handle_link(AdminAnalyticsService& service,
                                    const commands::ArgsView& args)
{
    commands::CommandResult err;
    AdminLinkRangeQuery query;
    if (!require_slug(args, &query.slug, &err)) {
        return err;
    }
    read_range(args, &query.from, &query.to);
    std::string json;
    std::string error;
    const auto status = service.linkDetail(query, &json, &error);
    return result_from(status, std::move(json));
}

/**
 * @brief Handler for `analytics.link_timeseries`.
 */
commands::CommandResult handle_link_timeseries(AdminAnalyticsService& service,
                                               const commands::ArgsView& args)
{
    commands::CommandResult err;
    AdminLinkRangeQuery query;
    if (!require_slug(args, &query.slug, &err)) {
        return err;
    }
    read_range(args, &query.from, &query.to);
    analytics::AggregateBucket bucket = analytics::AggregateBucket::day;
    if (const std::optional<std::string> b = args.get_string("bucket")) {
        bucket = bucket_of(*b);
    }
    std::string json;
    std::string error;
    const auto status = service.linkTimeseries(query, bucket, &json, &error);
    return result_from(status, std::move(json));
}

/**
 * @brief Handler for `analytics.link_referrers`.
 */
commands::CommandResult handle_link_referrers(AdminAnalyticsService& service,
                                              const commands::ArgsView& args)
{
    commands::CommandResult err;
    AdminLinkRangeQuery query;
    if (!require_slug(args, &query.slug, &err)) {
        return err;
    }
    read_range(args, &query.from, &query.to);
    std::size_t offset = 0;
    std::size_t limit = 50;
    read_paging(args, &offset, &limit);
    std::string json;
    std::string error;
    const auto status =
        service.linkReferrers(query, offset, limit, &json, &error);
    return result_from(status, std::move(json));
}

/**
 * @brief Handler for `analytics.link_visitors`.
 */
commands::CommandResult handle_link_visitors(AdminAnalyticsService& service,
                                             const commands::ArgsView& args)
{
    commands::CommandResult err;
    std::string slug;
    if (!require_slug(args, &slug, &err)) {
        return err;
    }
    std::size_t offset = 0;
    std::size_t limit = 50;
    read_paging(args, &offset, &limit);
    std::string json;
    std::string error;
    const auto status =
        service.linkVisitors(slug, offset, limit, &json, &error);
    return result_from(status, std::move(json));
}

/**
 * @brief Handler for `analytics.link_events` (T-158/T-159).
 */
commands::CommandResult handle_link_events(AdminAnalyticsService& service,
                                           const commands::ArgsView& args)
{
    commands::CommandResult err;
    AdminLinkEventsQuery query;
    if (!require_slug(args, &query.slug, &err)) {
        return err;
    }
    read_range(args, &query.from, &query.to);
    std::size_t offset = 0;
    std::size_t limit = 50;
    read_paging(args, &offset, &limit);
    query.offset = offset;
    query.limit = limit;
    // `status_code` arrives as a string (the list route forwards filters as
    // strings); parse digits-only and let the service enforce 100..599.
    if (const std::optional<std::string> sc = args.get_string("status_code")) {
        if (!sc->empty()) {
            bool digits = sc->size() <= 3;
            for (char c : *sc) {
                if (c < '0' || c > '9') {
                    digits = false;
                }
            }
            if (!digits) {
                err.error = commands::make_error(
                    commands::CommandErrorCode::invalid_field, "status_code");
                return err;
            }
            query.status_code = std::stoi(*sc);
        }
    }
    std::string json;
    std::string error;
    const auto status = service.linkEvents(query, &json, &error);
    return result_from(status, std::move(json));
}

}  // namespace

commands::CommandDescriptor makeAnalyticsOverviewDescriptor(
    AdminAnalyticsService& service)
{
    commands::CommandDescriptor descriptor;
    descriptor.name = "analytics.overview";
    descriptor.summary =
        "Dashboard totals and time series over redirects and identity data.";
    descriptor.args = make_overview_args();
    descriptor.permission = commands::Permission::read;
    descriptor.kind = commands::ExecutionKind::sync;
    descriptor.mutating = false;
    descriptor.handler =
        [&service](commands::CommandContext& /*ctx*/,
                   const commands::ArgsView& args) -> commands::CommandResult
    { return handle_overview(service, args); };
    return descriptor;
}

namespace
{

///< Shared boilerplate for a `read`, `sync`, non-mutating admin descriptor.
commands::CommandDescriptor make_read_descriptor(const char* name,
                                                 const char* summary,
                                                 std::vector<ArgSpec> args)
{
    commands::CommandDescriptor descriptor;
    descriptor.name = name;
    descriptor.summary = summary;
    descriptor.args = std::move(args);
    descriptor.permission = commands::Permission::read;
    descriptor.kind = commands::ExecutionKind::sync;
    descriptor.mutating = false;
    return descriptor;
}

}  // namespace

commands::CommandDescriptor makeAnalyticsLinksDescriptor(
    AdminAnalyticsService& service)
{
    ArgSpec status;
    status.name = "status";
    status.type = ArgType::enumeration;
    status.enum_values = {"all", "active", "disabled", "expired", "deleted"};
    status.default_value = "\"active\"";
    status.doc = "Lifecycle filter; defaults to active.";

    ArgSpec q;
    q.name = "q";
    q.type = ArgType::string;
    q.max_length = 256;
    q.doc = "Case-insensitive substring filter on slug/target URL.";

    ArgSpec tag;
    tag.name = "tag";
    tag.type = ArgType::string;
    tag.max_length = 256;
    tag.doc = "Exact-match tag filter.";

    ArgSpec campaign;
    campaign.name = "campaign";
    campaign.type = ArgType::string;
    campaign.max_length = 256;
    campaign.doc = "Exact-match campaign filter.";

    ArgSpec sort;
    sort.name = "sort";
    sort.type = ArgType::enumeration;
    sort.enum_values = {"created_at", "slug", "updated_at"};
    sort.default_value = "\"created_at\"";
    sort.doc = "Sort field.";

    ArgSpec order;
    order.name = "order";
    order.type = ArgType::enumeration;
    order.enum_values = {"asc", "desc"};
    order.default_value = "\"desc\"";
    order.doc = "Sort direction.";

    std::vector<ArgSpec> args = {std::move(status),
                                 std::move(q),
                                 std::move(tag),
                                 std::move(campaign),
                                 std::move(sort),
                                 std::move(order),
                                 offset_arg(),
                                 limit_arg(),
                                 from_arg(),
                                 to_arg()};
    commands::CommandDescriptor descriptor = make_read_descriptor(
        "analytics.links",
        "Enriched URL-pair list with per-row redirect and identity figures.",
        std::move(args));
    // `analytics.links` forwards `status` straight to the same lister as
    // `link.list`, so it must enforce the identical rule: `status=all|deleted`
    // raises the base `read` permission to `write` (T-71), so a read-only
    // session cannot enumerate soft-deleted links. Reuse the one shared helper
    // (`link_status_permission`) so the two surfaces can never drift; the
    // transport adds no permission layer of its own.
    descriptor.permission_for = commands::link_status_permission;
    descriptor.handler = [&service](commands::CommandContext& /*ctx*/,
                                    const commands::ArgsView& args_view)
        -> commands::CommandResult { return handle_links(service, args_view); };
    return descriptor;
}

commands::CommandDescriptor makeAnalyticsLinkDescriptor(
    AdminAnalyticsService& service)
{
    std::vector<ArgSpec> args = {slug_arg(), from_arg(), to_arg()};
    commands::CommandDescriptor descriptor =
        make_read_descriptor("analytics.link",
                             "Per-link analytics detail summary.",
                             std::move(args));
    descriptor.handler = [&service](commands::CommandContext& /*ctx*/,
                                    const commands::ArgsView& args_view)
        -> commands::CommandResult { return handle_link(service, args_view); };
    return descriptor;
}

commands::CommandDescriptor makeAnalyticsLinkTimeseriesDescriptor(
    AdminAnalyticsService& service)
{
    ArgSpec bucket;
    bucket.name = "bucket";
    bucket.type = ArgType::enumeration;
    bucket.enum_values = {"hour", "day", "week"};
    bucket.default_value = "\"day\"";
    bucket.doc = "Series bucket granularity; defaults to day.";

    std::vector<ArgSpec> args = {
        slug_arg(), from_arg(), to_arg(), std::move(bucket)};
    commands::CommandDescriptor descriptor =
        make_read_descriptor("analytics.link_timeseries",
                             "Per-link redirect time series.",
                             std::move(args));
    descriptor.handler =
        [&service](
            commands::CommandContext& /*ctx*/,
            const commands::ArgsView& args_view) -> commands::CommandResult
    { return handle_link_timeseries(service, args_view); };
    return descriptor;
}

commands::CommandDescriptor makeAnalyticsLinkReferrersDescriptor(
    AdminAnalyticsService& service)
{
    std::vector<ArgSpec> args = {
        slug_arg(), from_arg(), to_arg(), offset_arg(), limit_arg()};
    commands::CommandDescriptor descriptor =
        make_read_descriptor("analytics.link_referrers",
                             "Per-link referrer breakdown.",
                             std::move(args));
    descriptor.handler =
        [&service](
            commands::CommandContext& /*ctx*/,
            const commands::ArgsView& args_view) -> commands::CommandResult
    { return handle_link_referrers(service, args_view); };
    return descriptor;
}

commands::CommandDescriptor makeAnalyticsLinkVisitorsDescriptor(
    AdminAnalyticsService& service)
{
    std::vector<ArgSpec> args = {slug_arg(), offset_arg(), limit_arg()};
    commands::CommandDescriptor descriptor = make_read_descriptor(
        "analytics.link_visitors",
        "Per-link masked associated-visitor summaries (Admin-only).",
        std::move(args));
    // Admin-only (amended Task 05.0, T-167): the per-link visitors list is a
    // visitor traversal, so it carries `Permission::write` (the registry value
    // that means "Admin"). A read-only session is refused `not_authorized` by
    // the registry; read-only users keep the aggregate unique-visitor count on
    // the per-link summary.
    descriptor.permission = commands::Permission::write;
    descriptor.handler =
        [&service](
            commands::CommandContext& /*ctx*/,
            const commands::ArgsView& args_view) -> commands::CommandResult
    { return handle_link_visitors(service, args_view); };
    return descriptor;
}

commands::CommandDescriptor makeAnalyticsLinkEventsDescriptor(
    AdminAnalyticsService& service)
{
    ArgSpec status_code;
    status_code.name = "status_code";
    status_code.type = ArgType::string;  // forwarded as a string by the route
    status_code.max_length = 3;
    status_code.doc = "Exact HTTP status filter (100..599).";

    std::vector<ArgSpec> args = {slug_arg(),
                                 from_arg(),
                                 to_arg(),
                                 std::move(status_code),
                                 offset_arg(),
                                 limit_arg()};
    commands::CommandDescriptor descriptor = make_read_descriptor(
        "analytics.link_events",
        "Per-link recent redirect events (exact slug; no client_id_hash).",
        std::move(args));
    descriptor.handler =
        [&service](
            commands::CommandContext& /*ctx*/,
            const commands::ArgsView& args_view) -> commands::CommandResult
    { return handle_link_events(service, args_view); };
    return descriptor;
}

}  // namespace admin
}  // namespace url_shortener
