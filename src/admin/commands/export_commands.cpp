#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "url_shortener/admin/commands/export_commands.hpp"

#include "url_shortener/admin/service/export_formatter.hpp"
#include "url_shortener/admin/service/export_policy.hpp"
#include "url_shortener/admin/service/masking_service.hpp"
#include "url_shortener/analytics/aggregate_query.hpp"
#include "url_shortener/analytics/aggregate_stats.hpp"
#include "url_shortener/analytics/click_event.hpp"
#include "url_shortener/analytics/click_event_query.hpp"
#include "url_shortener/analytics/i_click_event_repository.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/utils.hpp"

namespace url_shortener
{
namespace admin
{

using commands::ArgSpec;
using commands::ArgsView;
using commands::ArgType;
using commands::CommandContext;
using commands::CommandDescriptor;
using commands::CommandError;
using commands::CommandErrorCode;
using commands::ExecutionKind;
using commands::JobBody;
using commands::JobOutcome;
using commands::make_error;
using commands::Permission;

namespace
{

///< Default export window when `from`/`to` are omitted: the last 24 hours
///< (bounded, matching the admin analytics overview default).
constexpr long long k_default_range_seconds = 24LL * 60LL * 60LL;

///< Defensive per-field output cap (bytes) applied to each untrusted event text
///< column, mirroring `AdminAnalyticsService::k_event_string_output_cap`.
constexpr std::size_t k_event_string_output_cap = 1024;

/**
 * @brief Epoch seconds of a wall-clock time point.
 */
long long epoch_of(std::chrono::system_clock::time_point tp)
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               tp.time_since_epoch())
        .count();
}

/**
 * @brief A wall-clock time point from UTC epoch seconds.
 */
std::chrono::system_clock::time_point tp_of(long long epoch)
{
    return std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
}

/**
 * @brief Resolves the inclusive export range from the args, applying the
 * default (last 24 h) when both `from` and `to` are omitted, then validates it
 * against the pinned caps (ExportPolicy).
 * @param args The validated argument view.
 * @param clock Clock for the default range; null uses a process `SystemClock`.
 * @param[out] from_incl Inclusive start epoch on success.
 * @param[out] to_incl Inclusive end epoch on success.
 * @param[out] error Receives a value-free reason on rejection.
 * @return `true` on a valid, in-cap range; `false` otherwise.
 */
bool resolve_range(const ArgsView& args,
                   const IClock* clock,
                   long long* from_incl,
                   long long* to_incl,
                   std::string* error)
{
    const std::optional<long long> from = args.get_int("from");
    const std::optional<long long> to = args.get_int("to");
    if (from.has_value() != to.has_value()) {
        if (error != nullptr) {
            *error = "from and to must be supplied together";
        }
        return false;
    }
    if (from.has_value()) {
        *from_incl = *from;
        *to_incl = *to;
    }
    else {
        static SystemClock s_clock;
        const long long now =
            epoch_of(clock != nullptr ? clock->now() : s_clock.now());
        *to_incl = now;
        *from_incl = now - k_default_range_seconds;
        if (*from_incl < 0) {
            *from_incl = 0;
        }
    }
    return ExportPolicy::validateRange(*from_incl, *to_incl, error);
}

/**
 * @brief Maps a validated `bucket` token to its `analytics::AggregateBucket`.
 *
 * Unknown tokens fall back to the daily bucket (the descriptor's default); the
 * bucket width is no longer needed by the export because the single bucketed
 * aggregate read now returns each bucket's 3xx subset directly.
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
 * @brief Serializes the `{"rows":n,"data":<string>}` inline export result.
 *
 * There is **no `path`** key: the admin runtime is inline-only (D1). @p data is
 * the whole file content (CSV text or a JSON array) delivered as a JSON string,
 * so the SPA saves it verbatim as a Blob.
 */
std::string build_result_json(std::uint64_t rows, const std::string& data)
{
    std::string out = "{\"rows\":";
    out += std::to_string(rows);
    out += ",\"data\":";
    out += jsonString(data);
    out += "}";
    return out;
}

/**
 * @brief The self-contained inputs an `export.analytics` body operates on.
 *
 * The body writes **no** audit row: a job body cannot know its own `j-` id
 * (allocated by `submit` after the factory runs), so completion/failure
 * auditing is done admin-side by `runExportResultRoute`, which knows the id and
 * can therefore stamp every completion/failure row with `target_id` (D4). This
 * also lets the reused `link.export` be audited without touching that shared
 * command.
 */
struct AnalyticsExportPlan
{
    analytics::IClickEventRepository* clicks = nullptr;
    bool csv = true;
    long long from_incl = 0;
    long long to_incl = 0;
    analytics::AggregateBucket bucket = analytics::AggregateBucket::day;
    std::optional<std::string> slug;
    std::optional<std::string> link_id;
};

/**
 * @brief Runs an `export.analytics` plan: per-bucket aggregate rows, inline.
 */
JobOutcome run_analytics_export(
    const std::shared_ptr<AnalyticsExportPlan>& plan,
    commands::IJobContext& ctx)
{
    const auto fail = [&](CommandErrorCode code,
                          const char* message) -> JobOutcome
    {
        JobOutcome out;
        out.ok = false;
        out.failure = make_error(code, message);
        return out;
    };

    // One bucketed read yields every active bucket (buckets with >=1 event)
    // with its aligned start, total count AND its 3xx subset
    // (`TimeBucketCount::successful_redirects`), all in a single pass over the
    // matched events. This replaces the former per-bucket re-scan (one clamped
    // GetAggregateStats per active bucket, up to ~8.8k full scans for an hourly
    // 366-day range) with O(events + buckets) work and one repository call
    // (close-review L3). No hot-path change, no export-specific SQL (req 1).
    analytics::AggregateQuery query;
    if (plan->slug.has_value()) {
        query.slug = *plan->slug;
    }
    if (plan->link_id.has_value()) {
        query.link_id = *plan->link_id;
    }
    query.from = tp_of(plan->from_incl);
    query.to = tp_of(plan->to_incl + 1);  // inclusive `to` -> half-open bound
    query.bucket = plan->bucket;

    analytics::AggregateStats stats;
    if (!plan->clicks->GetAggregateStats(query, &stats, nullptr)) {
        return fail(CommandErrorCode::internal, "export read error");
    }

    // Row cap: one row per active bucket (T-233); over it the job fails with no
    // partial body.
    if (stats.time_buckets.size() > ExportPolicy::k_analytics_row_cap) {
        return fail(CommandErrorCode::invalid_field,
                    "result too large; narrow the range/filter");
    }

    ctx.set_total(stats.time_buckets.size());

    std::string inline_buf;
    if (plan->csv) {
        inline_buf += analyticsCsvHeader();
    }
    else {
        inline_buf += "[";
    }

    std::uint64_t rows = 0;
    bool first = true;
    for (const analytics::TimeBucketCount& bucket : stats.time_buckets) {
        if (ctx.cancel_requested()) {
            JobOutcome out;
            out.ok = false;
            out.cancelled = true;
            return out;
        }

        const long long bucket_start = epoch_of(bucket.bucket_start);

        AnalyticsExportRow row;
        row.bucket_start = bucket_start;
        // `redirects` is the per-bucket total straight from the bucketed
        // aggregate (`bucket.count`), which reflects the half-open [from, to+1)
        // bound — identical to the live overview series point for this bucket.
        // The 3xx subset comes from the SAME pass (`successful_redirects`),
        // counted over exactly the events in this bucket within [from, to+1),
        // so it matches what the former clamped per-bucket re-scan returned
        // (req 1, no drift). The `<= count` clamp is defensive (the invariant
        // holds by construction).
        row.redirects = bucket.count;
        row.successful_redirects = bucket.successful_redirects <= bucket.count
            ? bucket.successful_redirects
            : bucket.count;
        row.failed_redirects = bucket.count - row.successful_redirects;
        row.suspicious = 0;  // 0 until Tasks 05.0/06.0 (matches live overview)

        const std::string row_text =
            plan->csv ? analyticsCsvRow(row) : analyticsJsonRow(row);
        // Project the next size and fail BEFORE appending so no partial body is
        // emitted (T-233); +1 covers a JSON separator/closing bracket.
        if (inline_buf.size() + row_text.size() + 1
            > ExportPolicy::k_max_inline_bytes)
        {
            return fail(CommandErrorCode::invalid_field,
                        "result too large; narrow the range/filter");
        }
        if (!plan->csv && !first) {
            inline_buf += ",";
        }
        first = false;
        inline_buf += row_text;
        ++rows;
        ctx.advance(1);
    }
    if (!plan->csv) {
        inline_buf += "]";
    }

    JobOutcome out;
    out.ok = true;
    out.result_json = build_result_json(rows, inline_buf);
    return out;
}

/**
 * @brief The self-contained inputs an `export.events` body operates on.
 *
 * Like @ref AnalyticsExportPlan, the body writes no audit row: completion and
 * failure are audited admin-side (with the job id) by `runExportResultRoute`.
 */
struct EventsExportPlan
{
    analytics::IClickEventRepository* clicks = nullptr;
    std::shared_ptr<MaskingService> masking;
    bool csv = true;
    std::optional<std::string> slug;  // unset => slug-less dump (D2)
    long long from_incl = 0;
    long long to_incl = 0;
    std::optional<int> status_code;
};

/**
 * @brief Runs an `export.events` plan: masked redirect-event rows, inline.
 */
JobOutcome run_events_export(const std::shared_ptr<EventsExportPlan>& plan,
                             commands::IJobContext& ctx)
{
    const auto fail = [&](CommandErrorCode code,
                          const char* message) -> JobOutcome
    {
        JobOutcome out;
        out.ok = false;
        out.failure = make_error(code, message);
        return out;
    };

    const bool with_slug = !plan->slug.has_value();  // slug-less => label rows

    std::string inline_buf;
    if (plan->csv) {
        inline_buf += eventsCsvHeader(*plan->masking, with_slug);
    }
    else {
        inline_buf += "[";
    }

    std::uint64_t rows = 0;
    std::size_t offset = 0;
    bool first = true;
    for (;;) {
        if (ctx.cancel_requested()) {
            JobOutcome out;
            out.ok = false;
            out.cancelled = true;
            return out;
        }

        analytics::ClickEventQuery query;
        if (plan->slug.has_value()) {
            query.slug = *plan->slug;
        }
        query.from = tp_of(plan->from_incl);
        query.to = tp_of(plan->to_incl + 1);  // inclusive `to` -> half-open
        if (plan->status_code.has_value()) {
            query.status_code = static_cast<std::uint16_t>(*plan->status_code);
        }
        query.sort_by = analytics::ClickEventSort::occurred_at;
        query.descending = true;
        query.offset = offset;
        query.limit =
            ExportPolicy::k_events_page_size;  // bounded batch (req 3)

        analytics::ClickEventPage page;
        if (!plan->clicks->ListEvents(query, &page, nullptr)) {
            return fail(CommandErrorCode::internal, "export read error");
        }
        if (page.items.empty()) {
            break;
        }

        for (const analytics::ClickEvent& event : page.items) {
            // Row cap FIRST: fail before producing the row past the cap, so no
            // partial body is emitted (T-233/D2).
            if (rows >= ExportPolicy::k_events_row_cap) {
                return fail(CommandErrorCode::invalid_field,
                            "result too large; narrow the range/filter");
            }
            const std::string* slug_label = with_slug ? &event.slug : nullptr;
            std::string row_text;
            if (plan->csv) {
                row_text = eventsCsvRow(*plan->masking,
                                        event,
                                        k_event_string_output_cap,
                                        slug_label);
            }
            else {
                appendMaskedClickEventJson(&row_text,
                                           *plan->masking,
                                           event,
                                           k_event_string_output_cap,
                                           slug_label);
            }
            if (inline_buf.size() + row_text.size() + 1
                > ExportPolicy::k_max_inline_bytes)
            {
                return fail(CommandErrorCode::invalid_field,
                            "result too large; narrow the range/filter");
            }
            if (!plan->csv && !first) {
                inline_buf += ",";
            }
            first = false;
            inline_buf += row_text;
            ++rows;
            ctx.advance(1);
        }

        offset += page.items.size();
        if (offset >= page.total) {
            break;
        }
    }
    if (!plan->csv) {
        inline_buf += "]";
    }

    JobOutcome out;
    out.ok = true;
    out.result_json = build_result_json(rows, inline_buf);
    return out;
}

/**
 * @brief Shared `format` arg (`csv`|`json`, required) for both export commands.
 */
ArgSpec format_arg()
{
    ArgSpec format;
    format.name = "format";
    format.type = ArgType::enumeration;
    format.required = true;
    format.enum_values = {"csv", "json"};
    format.doc = "Wire format of the exported stream: csv or json.";
    return format;
}

ArgSpec epoch_arg(const char* name, const char* doc)
{
    ArgSpec spec;
    spec.name = name;
    spec.type = ArgType::integer;
    spec.min = 0;
    spec.max = ExportPolicy::k_max_epoch_seconds;
    spec.doc = doc;
    return spec;
}

std::vector<ArgSpec> make_analytics_export_args()
{
    ArgSpec bucket;
    bucket.name = "bucket";
    bucket.type = ArgType::enumeration;
    bucket.enum_values = {"hour", "day", "week"};
    bucket.default_value = "\"day\"";
    bucket.doc = "Aggregate bucket granularity; defaults to day.";

    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.max_length = 64;
    slug.doc = "Restrict the export to one slug.";

    ArgSpec link_id;
    link_id.name = "link_id";
    link_id.type = ArgType::string;
    link_id.max_length = 64;
    link_id.doc = "Restrict the export to one link id.";

    return {format_arg(),
            epoch_arg("from", "Inclusive window start, UTC epoch seconds."),
            epoch_arg("to", "Inclusive window end, UTC epoch seconds."),
            std::move(bucket),
            std::move(slug),
            std::move(link_id)};
}

std::vector<ArgSpec> make_events_export_args()
{
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.max_length = 64;
    slug.doc =
        "Restrict the export to one slug; omit for a capped slug-less dump.";

    ArgSpec status;
    status.name = "status_code";
    status.type = ArgType::integer;
    status.min = 100;
    status.max = 599;
    status.doc = "Exact HTTP status filter (100..599).";

    return {format_arg(),
            std::move(slug),
            epoch_arg("from", "Inclusive window start, UTC epoch seconds."),
            epoch_arg("to", "Inclusive window end, UTC epoch seconds."),
            std::move(status)};
}

}  // namespace

CommandDescriptor makeExportAnalyticsDescriptor(const ExportCommandDeps& deps)
{
    CommandDescriptor descriptor;
    descriptor.name = "export.analytics";
    descriptor.summary =
        "Export aggregate redirect analytics (per-bucket counts) inline.";
    descriptor.args = make_analytics_export_args();
    descriptor.permission = Permission::read;
    descriptor.kind = ExecutionKind::job;
    descriptor.mutating = false;
    descriptor.supports_dry_run = false;
    // Deep-copy the needed collaborators into the factory; the body captures
    // process-wide raw pointers and plain values only (threat model T-87).
    analytics::IClickEventRepository* clicks = deps.clicks;
    const IClock* clock = deps.clock;
    descriptor.job_factory =
        [clicks, clock](
            const CommandContext& /*ctx*/,
            const ArgsView& args) -> std::variant<JobBody, CommandError>
    {
        long long from_incl = 0;
        long long to_incl = 0;
        std::string range_error;
        if (!resolve_range(args, clock, &from_incl, &to_incl, &range_error)) {
            return make_error(CommandErrorCode::invalid_field, range_error);
        }
        auto plan = std::make_shared<AnalyticsExportPlan>();
        plan->clicks = clicks;
        plan->csv = args.get_string("format").value_or("csv") == "csv";
        plan->from_incl = from_incl;
        plan->to_incl = to_incl;
        plan->bucket = bucket_of(args.get_string("bucket").value_or("day"));
        if (const std::optional<std::string> slug = args.get_string("slug")) {
            plan->slug = *slug;
        }
        if (const std::optional<std::string> link_id =
                args.get_string("link_id"))
        {
            plan->link_id = *link_id;
        }
        return JobBody {[plan](commands::IJobContext& job_ctx)
                        { return run_analytics_export(plan, job_ctx); }};
    };
    return descriptor;
}

CommandDescriptor makeExportEventsDescriptor(const ExportCommandDeps& deps)
{
    CommandDescriptor descriptor;
    descriptor.name = "export.events";
    descriptor.summary =
        "Export masked raw redirect events inline (Admin only).";
    descriptor.args = make_events_export_args();
    // Base `read`; the hook raises to `write` so raw-event export is Admin-only
    // on creation (ADR 0004 §5/§6/§11). `command.list` reports the base `read`.
    descriptor.permission = Permission::read;
    descriptor.permission_for = &ExportPolicy::eventsPermissionFor;
    descriptor.kind = ExecutionKind::job;
    descriptor.mutating = false;
    descriptor.supports_dry_run = false;
    analytics::IClickEventRepository* clicks = deps.clicks;
    const IClock* clock = deps.clock;
    std::shared_ptr<MaskingService> masking = deps.masking;
    descriptor.job_factory =
        [clicks, clock, masking](
            const CommandContext& /*ctx*/,
            const ArgsView& args) -> std::variant<JobBody, CommandError>
    {
        long long from_incl = 0;
        long long to_incl = 0;
        std::string range_error;
        if (!resolve_range(args, clock, &from_incl, &to_incl, &range_error)) {
            return make_error(CommandErrorCode::invalid_field, range_error);
        }
        auto plan = std::make_shared<EventsExportPlan>();
        plan->clicks = clicks;
        plan->masking = masking;
        plan->csv = args.get_string("format").value_or("csv") == "csv";
        if (const std::optional<std::string> slug = args.get_string("slug")) {
            plan->slug = *slug;
        }
        plan->from_incl = from_incl;
        plan->to_incl = to_incl;
        if (const std::optional<long long> status = args.get_int("status_code"))
        {
            plan->status_code = static_cast<int>(*status);
        }
        return JobBody {[plan](commands::IJobContext& job_ctx)
                        { return run_events_export(plan, job_ctx); }};
    };
    return descriptor;
}

void registerExportCommands(commands::CommandRegistry& registry,
                            const ExportCommandDeps& deps)
{
    registry.add(makeExportAnalyticsDescriptor(deps));
    registry.add(makeExportEventsDescriptor(deps));
}

}  // namespace admin
}  // namespace url_shortener
