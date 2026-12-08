#pragma once

#include <cstddef>
#include <string>

#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/command_descriptor.hpp"

namespace url_shortener
{
namespace admin
{

/**
 * @brief The pinned export caps and the raw-event permission raise for the
 * admin export commands (Task 08.0 subtask 02; ADR 0004 §5/§6/§11, threat model
 * T-224/T-233).
 *
 * A stateless policy object consulted by the `export.analytics`/`export.events`
 * job factories (never a controller). It owns no state; every member is a pure
 * function or a compile-time constant, so a copy is free and safe to share
 * across threads. The caps all reuse or derive from a shipped constant, with a
 * one-line justification on each; the permission raise gates raw-event export
 * to `Admin`.
 */
class ExportPolicy
{
public:
    ///< Maximum inclusive export time span, in seconds (366 days). Reuses the
    ///< admin `TimeRange`/`AggregateQueryValidator` cap every analytics read
    ///< already enforces; a slug-less `export.events` is bounded by the same
    ///< window (T-224, standing req 6).
    static constexpr long long k_max_range_seconds = 366LL * 24LL * 60LL * 60LL;

    ///< Inclusive upper bound on an accepted `from`/`to` epoch (4,000,000,000
    ///< s, ~2096). Rejecting anything above it keeps the internal range
    ///< arithmetic far from `long long` overflow, matching
    ///< `AdminAnalyticsService` and the admin `TimeRange` layer.
    static constexpr long long k_max_epoch_seconds = 4'000'000'000LL;

    ///< `export.events` row cap: 50 000 masked redirect-event rows. Bounds the
    ///< unindexed scan of the never-trimmed in-memory `click_events` store
    ///< (T-224) independent of row width; over it the job fails with no partial
    ///< body (T-233).
    static constexpr std::size_t k_events_row_cap = 50000;

    ///< `export.analytics` row cap: 10 000 aggregate (per-bucket) rows.
    ///< 366 d × 24 hourly buckets = 8 784; 10 000 covers the maximum hourly
    ///< span plus filter headroom.
    static constexpr std::size_t k_analytics_row_cap = 10000;

    ///< Inline result size cap (every export kind), 1 MiB. Mirrors the shipped
    ///< `commands::kMaxInlineExportBytes`; over it the job fails
    ///< `invalid_request` with no partial body (T-233, standing req 15).
    static constexpr std::size_t k_max_inline_bytes = 1024 * 1024;

    ///< Bounded batch size when paging `click_events` for `export.events`, so a
    ///< large export never holds the store lock across the whole scan (T-224).
    ///< Reuses the shipped management-plane listing cap.
    static constexpr std::size_t k_events_page_size = 500;

    /**
     * @brief The `permission_for` raise for `export.events` (ADR 0004
     * §5/§6/§11).
     *
     * Raw redirect-event export is Admin-only, so the hook raises the base
     * `read` permission to `write` **unconditionally** — every raw-event
     * export, slug-scoped or slug-less, requires `write` (the
     * `exports:create_raw` precedent). Pure and never throwing (a
     * `permission_for` contract).
     * @param args The validated argument view (unused; the raise is
     * argument-independent).
     * @return Always @ref commands::Permission::write.
     */
    static commands::Permission eventsPermissionFor(
        const commands::ArgsView& args);

    /**
     * @brief Validates a resolved inclusive export range against the pinned
     * caps.
     *
     * Rejects when either epoch is negative or above @ref k_max_epoch_seconds,
     * when `from > to`, or when the inclusive span exceeds
     * @ref k_max_range_seconds (366 days). Pure; no store access.
     * @param from_incl Inclusive window start, UTC epoch seconds.
     * @param to_incl Inclusive window end, UTC epoch seconds.
     * @param[out] error If non-null and the range is rejected, receives a
     * fixed, value-free reason (never an argument value); left untouched on
     * success.
     * @return `true` when the range is within every cap; `false` otherwise
     * (with
     * @p error set when non-null).
     */
    static bool validateRange(long long from_incl,
                              long long to_incl,
                              std::string* error);
};

}  // namespace admin
}  // namespace url_shortener
