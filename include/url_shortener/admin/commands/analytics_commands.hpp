#pragma once

#include "url_shortener/commands/command_descriptor.hpp"

namespace url_shortener
{
namespace commands
{
class CommandRegistry;
}

namespace admin
{
class AdminAnalyticsService;

/**
 * @brief Builds the `analytics.overview` command descriptor (ADR 0004 §6/§12).
 *
 * A `read`, `sync`, non-mutating command whose args are `from?`/`to?`
 * (inclusive UTC epoch seconds), `bucket?` (`hour`/`day`/`week`, default
 * `day`), `slug?`, and `link_id?`. The handler resolves the range (defaulting
 * to the last 24 hours), delegates to @p service, and serializes the
 * `{range,totals,series}` result; a bad range maps to `invalid_field`, a
 * backing-store failure to `storage_failure`. Registered **only** into the
 * admin runtime (never the public registry), so it never leaks into the public
 * command catalog or `command.list`.
 *
 * @param service The analytics service the handler delegates to; borrowed by
 * reference and must outlive the registry the descriptor is added to.
 * @return The `analytics.overview` descriptor.
 */
commands::CommandDescriptor makeAnalyticsOverviewDescriptor(
    AdminAnalyticsService& service);

/**
 * @brief Builds the `analytics.links` command descriptor (ADR 0004 §6, Task
 * 04.0/02): the enriched URL-pair list.
 *
 * `read`, `sync`, non-mutating. Args mirror `link.list` (`status?`, `q?`,
 * `tag?`, `campaign?`, `sort?`, `order?`, `offset?`, `limit?`) plus
 * `from?`/`to?` (epoch seconds, scoping only the identity figures). The result
 * is
 * `{items:[...],offset,limit,total,tracking{available}}`;
 * redirect/last-redirect are lifetime, identity figures and `suspicious_pct`
 * are `0` until Tasks 05.0/06.0. Registered only into the admin runtime.
 * @param service The analytics service; borrowed, must outlive the registry.
 * @return The descriptor.
 */
commands::CommandDescriptor makeAnalyticsLinksDescriptor(
    AdminAnalyticsService& service);

/**
 * @brief Builds the `analytics.link` command descriptor (per-link detail).
 *
 * `read`, `sync`. Args `slug` (required), `from?`/`to?`. A well-formed unknown
 * slug is `not_found`. Range-windowed `redirects`; lifetime `last_redirect`;
 * identity figures `0` until Tasks 05.0/06.0; top-level `tracking{available}`.
 * @param service The analytics service; borrowed, must outlive the registry.
 * @return The descriptor.
 */
commands::CommandDescriptor makeAnalyticsLinkDescriptor(
    AdminAnalyticsService& service);

/**
 * @brief Builds the `analytics.link_timeseries` command descriptor.
 *
 * `read`, `sync`. Args `slug` (required), `from?`/`to?`, `bucket?`
 * (`hour`/`day`/`week`, default `day`). Result
 * `{buckets:[{bucket_start,count}]}` zero-filled with the overview's bucket
 * rules. Unknown slug -> `not_found`.
 * @param service The analytics service; borrowed, must outlive the registry.
 * @return The descriptor.
 */
commands::CommandDescriptor makeAnalyticsLinkTimeseriesDescriptor(
    AdminAnalyticsService& service);

/**
 * @brief Builds the `analytics.link_referrers` command descriptor.
 *
 * `read`, `sync`. Args `slug` (required), `from?`/`to?`, `offset?`/`limit?`.
 * Result `{items:[{referrer,count}],offset,limit,total}`. Empty until Tasks
 * 05.0/06.0; unknown slug -> `not_found`.
 * @param service The analytics service; borrowed, must outlive the registry.
 * @return The descriptor.
 */
commands::CommandDescriptor makeAnalyticsLinkReferrersDescriptor(
    AdminAnalyticsService& service);

/**
 * @brief Builds the `analytics.link_visitors` command descriptor (masked).
 *
 * `read`, `sync`. Args `slug` (required), `offset?`/`limit?`. Result
 * `{items:[masked-visitor],offset,limit,total,tracking{available}}` — an empty
 * page plus `tracking{available:false}` while tracking is unavailable (ADR 0004
 * §11). Unknown slug -> `not_found`.
 * @param service The analytics service; borrowed, must outlive the registry.
 * @return The descriptor.
 */
commands::CommandDescriptor makeAnalyticsLinkVisitorsDescriptor(
    AdminAnalyticsService& service);

/**
 * @brief Builds the `analytics.link_events` command descriptor (T-158/T-159).
 *
 * `read`, `sync`. Args `slug` (required), `from?`/`to?`, `status_code?`,
 * `offset?`/`limit?`. Backed by the exact-slug `ListEvents`; projection is
 * exactly `event_id,occurred_at,status_code,domain,referrer,user_agent` —
 * **never** `client_id_hash`. Newest first; unknown slug -> `not_found`.
 * @param service The analytics service; borrowed, must outlive the registry.
 * @return The descriptor.
 */
commands::CommandDescriptor makeAnalyticsLinkEventsDescriptor(
    AdminAnalyticsService& service);

}  // namespace admin
}  // namespace url_shortener
