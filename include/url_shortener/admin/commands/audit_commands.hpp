#pragma once

#include "url_shortener/commands/command_descriptor.hpp"

namespace url_shortener
{

namespace storage
{
class IAdminAuditRepository;
}  // namespace storage

namespace admin
{

/**
 * @brief Builds the `audit.list` descriptor: the Admin-only, read-only window
 * over the unified `admin_audit_log` trail (ADR 0004 §6, Task 07.0 ruling 6).
 *
 * **Permission is `manage_users` (Admin-only), not `read` (T-192).** The trail
 * is the console's security-operations log — it aggregates who logged in and
 * failed, which Admin created/disabled/demoted whom, the `source_ip_hash`, and
 * attacker-seeded failed-login usernames — so it aligns with "who may
 * administer security" rather than "who may read resources". A read-only
 * (`ControlSet::User`) session is refused with `not_authorized` inside
 * `CommandRegistry::execute`, before the repository runs. No new `Permission`
 * enum value is introduced. The command is non-mutating and is registered
 * **only** in the admin runtime, so it is absent from the public/local
 * registries and the generated public catalog (T-190).
 *
 * @par Closed ArgSpec
 * `from?`/`to?` (UTC epoch seconds, each capped at 4,000,000,000; the handler
 * rejects a `from > to` or an over-366-day span via the route), `user?`/
 * `action?`/`result?`/`target_type?`/`target_id?` (exact-match strings, byte-
 * capped at 128, control-stripped at write time), and paging
 * (`offset?`/`limit?`, `limit` capped at 500). Ordering is fixed newest-first;
 * there is no client-chosen sort.
 *
 * @par Console projection (never the raw row)
 * Each item is EXACTLY `occurred_at`, `console_user`, `transport`, `action`,
 * `target_type?`, `target_id?`, `result`, `request_id?`, `fields` (argument
 * NAMES parsed from `metadata_json.fields`; absent/malformed metadata yields an
 * empty array, never the raw JSON), and `source_present` (boolean). The
 * `source_ip_hash` VALUE is **never** returned, truncated or otherwise (T-193);
 * absent optional values are omitted (never `null`); every string is JSON-
 * escaped and additionally output-capped as defense in depth (values were
 * already sanitized/capped at write time). The result envelope is
 * `{"items":[AuditView...],"total":N}`.
 *
 * @param repo The `admin_audit_log` port the handler queries; borrowed, must
 * outlive the registry that holds the returned descriptor.
 * @return The `audit.list` descriptor bound to @p repo.
 */
commands::CommandDescriptor makeAuditListDescriptor(storage::IAdminAuditRepository& repo);

}  // namespace admin
}  // namespace url_shortener
