#pragma once

#include "url_shortener/commands/command_descriptor.hpp"

namespace url_shortener
{
namespace storage
{
class IVisitorProfileRepository;
class IFingerprintRepository;
class IIpAddressRepository;
}  // namespace storage

namespace admin
{

/**
 * @brief Builds the `visitor.list` command descriptor (ADR 0004 §6, Task 05.0).
 *
 * Admin-only (`Permission::write`), `sync`, non-mutating. Args: paging
 * (`offset`/`limit`), a fixed `sort`/`order` (the route's `sort_by` allowlist
 * is `last_seen_at`/`first_seen_at`/`redirect_count`/`current_risk_score`,
 * default `last_seen_at desc`), and an optional exact-match `risk_level` enum —
 * **no** free-text `q` and no hash filter (T-170). Result:
 * `{items:[VisitorProfileView], offset, limit, total}`; every id is a
 * surrogate, never a `*_hash` (T-168).
 * @param repo The visitor-profile repository; borrowed, must outlive the
 * registry.
 * @return The `visitor.list` descriptor.
 */
commands::CommandDescriptor makeVisitorListDescriptor(
    storage::IVisitorProfileRepository& repo);

/**
 * @brief Builds the `visitor.get` command descriptor (ADR 0004 §6, Task 05.0).
 *
 * Admin-only, `sync`, non-mutating. Arg: `id` (surrogate). Result: a
 * `VisitorProfileView` plus `{related:{fingerprints_total, ips_total,
 * events_total}}`. A non-existent id yields `not_found`; a malformed id (should
 * not reach here — the `{id}` token validated it) yields `invalid_field`.
 * @param repo The visitor-profile repository; borrowed, must outlive the
 * registry.
 * @return The `visitor.get` descriptor.
 */
commands::CommandDescriptor makeVisitorGetDescriptor(
    storage::IVisitorProfileRepository& repo);

/**
 * @brief Builds the `visitor.related` command descriptor (ADR 0004 §6,
 * Task 05.0).
 *
 * Admin-only, `sync`, non-mutating. Args: `id` (surrogate), `relation`
 * (`events`|`fingerprints`|`ips`, wired as a constant per route — one declared
 * route per relation), and paging. Result: `{items:[…], offset, limit, total}`
 * whose item shape depends on the relation (fingerprints → `{id, provider,
 * confidence, last_seen_at, current_risk_level}`; ips → `{id, ip_coarse,
 * last_seen_at, current_risk_level}`; events → `{occurred_at, slug, risk_level,
 * referrer}` with the referrer rendered origin-only + control-stripped, V-8).
 * @param repo The visitor-profile repository; borrowed, must outlive the
 * registry.
 * @return The `visitor.related` descriptor.
 */
commands::CommandDescriptor makeVisitorRelatedDescriptor(
    storage::IVisitorProfileRepository& repo);

/**
 * @brief Builds the `fingerprint.list` command descriptor (ADR 0004 §6, Task
 * 05.0 subtask 02).
 *
 * Admin-only (`Permission::write`), `sync`, non-mutating. Args: paging, a fixed
 * `sort`/`order` (allowlist `last_seen_at`/`first_seen_at`/`redirect_count`/
 * `current_risk_score`/`confidence`, default `last_seen_at desc`), an optional
 * exact `provider`, and an optional exact-match `risk_level` enum — **no**
 * free-text `q` and no hash filter (T-170). Result:
 * `{items:[FingerprintView], offset, limit, total}`; every id is a surrogate,
 * never a `*_hash` and never a raw component (T-168).
 * @param repo The fingerprint repository; borrowed, must outlive the registry.
 * @return The `fingerprint.list` descriptor.
 */
commands::CommandDescriptor makeFingerprintListDescriptor(
    storage::IFingerprintRepository& repo);

/**
 * @brief Builds the `fingerprint.get` command descriptor (ADR 0004 §6, Task
 * 05.0 subtask 02).
 *
 * Admin-only, `sync`, non-mutating. Arg: `id` (surrogate). Result: a
 * `FingerprintView` plus `{signals:[{name,value}], risk_reasons:[]}` —
 * `signals` is **absent** when none recorded (never `null`, T-185);
 * `risk_reasons` is an empty array pre-06.0. Never a `*_hash` and never a raw
 * component.
 * @param repo The fingerprint repository; borrowed, must outlive the registry.
 * @return The `fingerprint.get` descriptor.
 */
commands::CommandDescriptor makeFingerprintGetDescriptor(
    storage::IFingerprintRepository& repo);

/**
 * @brief Builds the `fingerprint.related` command descriptor (ADR 0004 §6, Task
 * 05.0 subtask 02).
 *
 * Admin-only, `sync`, non-mutating. Args: `id` (surrogate), `relation`
 * (`events`|`ips`|`regenerations`, wired as a constant per route), and paging.
 * Result: `{items:[…], offset, limit, total}` whose item shape depends on the
 * relation (events → `{occurred_at, slug, risk_level, referrer}` origin-only;
 * ips → `{id, ip_coarse, last_seen_at, current_risk_level}`; regenerations →
 * `{occurred_at}`).
 * @param repo The fingerprint repository; borrowed, must outlive the registry.
 * @return The `fingerprint.related` descriptor.
 */
commands::CommandDescriptor makeFingerprintRelatedDescriptor(
    storage::IFingerprintRepository& repo);

/**
 * @brief Builds the `ip.list` command descriptor (ADR 0004 §6, Task 05.0
 * subtask 02).
 *
 * Admin-only, `sync`, non-mutating. Args: paging, a fixed `sort`/`order`
 * (allowlist `last_seen_at`/`first_seen_at`/`redirect_count`/
 * `current_risk_score`, default `last_seen_at desc`), and an optional
 * exact-match `risk_level` enum. Result: `{items:[IpView], offset, limit,
 * total}` where each item carries only the coarse `ip_coarse` network and the
 * surrogate `id` — never `ip_hash` and never a full IP (T-168/T-169). No
 * `ips:read_full` branch.
 * @param repo The IP-address repository; borrowed, must outlive the registry.
 * @return The `ip.list` descriptor.
 */
commands::CommandDescriptor makeIpListDescriptor(
    storage::IIpAddressRepository& repo);

/**
 * @brief Builds the `ip.get` command descriptor (ADR 0004 §6, Task 05.0
 * subtask 02).
 *
 * Admin-only, `sync`, non-mutating. Arg: `id` (surrogate). Result: an `IpView`
 * (coarse `ip_coarse` + surrogate `id`; never `ip_hash`, never a full IP). A
 * non-existent id yields `not_found`.
 * @param repo The IP-address repository; borrowed, must outlive the registry.
 * @return The `ip.get` descriptor.
 */
commands::CommandDescriptor makeIpGetDescriptor(
    storage::IIpAddressRepository& repo);

/**
 * @brief Builds the `ip.related` command descriptor (ADR 0004 §6, Task 05.0
 * subtask 02).
 *
 * Admin-only, `sync`, non-mutating. Args: `id` (surrogate), `relation`
 * (`events`|`fingerprints`|`visitors`, wired as a constant per route), and
 * paging. Result: `{items:[…], offset, limit, total}` whose item shape depends
 * on the relation (events → `{occurred_at, slug, risk_level, referrer}`;
 * fingerprints → `{id, provider, confidence, last_seen_at,
 * current_risk_level}`; visitors → `{id, last_seen_at, redirect_count,
 * current_risk_level}`).
 * @param repo The IP-address repository; borrowed, must outlive the registry.
 * @return The `ip.related` descriptor.
 */
commands::CommandDescriptor makeIpRelatedDescriptor(
    storage::IIpAddressRepository& repo);

}  // namespace admin
}  // namespace url_shortener
