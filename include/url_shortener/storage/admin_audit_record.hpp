#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace url_shortener::storage
{

/**
 * @brief One row of the unified admin audit trail, `admin_audit_log`
 * (ADR 0004 §8/§12).
 *
 * A richer value type than the command-layer `commands::AuditRecord` (which is
 * **not** modified, because every other transport shares it): it carries the
 * admin-only columns `source_ip_hash`, `request_id`, and `target_type`. Rows
 * are written by two sources - the `admin::PersistentAuditSink` (one per
 * mutating command, mapped from a `commands::AuditRecord`) and the admin
 * transport (login/logout/denied events) - and read back by the `audit.list`
 * command (Task 07.0).
 *
 * Security invariant (contract C6/C7): a row carries **no argument values and
 * no secrets**. `source_ip_hash` is an HMAC of the peer address, never the raw
 * IP; `console_user`/`action`/`target_id` are diagnostic labels only. Every
 * field is control-byte-stripped before it is stored (so a hostile slug or
 * principal can neither forge a log line nor a JSON row).
 */
struct AdminAuditRecord
{
    ///< Opaque unique row id (e.g. a random hex token). Empty on an input
    ///< record: the repository assigns one on @ref
    ///< IAdminAuditRepository::append when empty.
    std::string id;

    ///< Event time as epoch seconds (UTC). Set by the writer; the repository
    ///< stores it verbatim.
    std::int64_t occurred_at = 0;

    ///< Acting console principal (username for a logged-in admin, or the
    ///< command caller's principal label). A diagnostic label, never a secret
    ///< or an argument value.
    std::string console_user;

    ///< Originating transport, e.g. `"admin"` for transport auth events or the
    ///< command caller's transport (`"admin"`/`"rest"`/`"cli"`/...).
    std::string transport;

    ///< The audited action: a command name (`"user.disable"`) for command rows,
    ///< or a transport event name (`"login.success"`/`"login.failure"`/
    ///< `"logout"`/`"permission_denied"`) for transport rows.
    std::string action;

    ///< The kind of target the action touched (e.g. `"user"`, `"link"`,
    ///< `"session"`). Absent for command-sourced rows (the command layer does
    ///< not carry a typed target).
    std::optional<std::string> target_type;

    ///< The affected target identifier (slug/username/job id). Empty when the
    ///< attempt produced no target (a denial or an invalid-argument attempt).
    ///< Never an argument value.
    std::string target_id;

    ///< HMAC of the peer IP for transport rows (never the raw IP). Absent for
    ///< command-sourced rows (the command layer carries no peer).
    std::optional<std::string> source_ip_hash;

    ///< How the attempt ended: `"ok"`/`"success"`/`"failure"`, or the wire name
    ///< of the command error code it failed with (e.g. `"not_authorized"`).
    std::string result;

    ///< Correlation id for transport rows. Absent for command-sourced rows.
    std::optional<std::string> request_id;

    ///< Compact JSON object of non-secret, value-free structured context, built
    ///< only with the sanctioned JSON helpers (`core/utils.hpp`). Absent when
    ///< no metadata was attached; never carries argument values or secrets.
    std::optional<std::string> metadata_json;
};

/**
 * @brief Filter/paging parameters for an `admin_audit_log` query
 * (ADR 0004 §6 `audit.list`). All filters are optional and ANDed together;
 * results are newest-first.
 */
struct AdminAuditQuery
{
    ///< Inclusive lower bound on `occurred_at` (epoch seconds); unset = no
    ///< lower bound.
    std::optional<std::int64_t> from;

    ///< Inclusive upper bound on `occurred_at` (epoch seconds); unset = no
    ///< upper bound.
    std::optional<std::int64_t> to;

    ///< Exact-match `console_user` filter; unset = any user.
    std::optional<std::string> user;

    ///< Exact-match `action` filter; unset = any action.
    std::optional<std::string> action;

    ///< Exact-match `result` filter; unset = any result.
    std::optional<std::string> result;

    ///< Exact-match `target_type` filter; unset = any target type.
    std::optional<std::string> target_type;

    ///< Exact-match `target_id` filter; unset = any target id.
    std::optional<std::string> target_id;

    ///< Number of newest rows to skip before the window (paging). Default 0.
    std::size_t offset = 0;

    ///< Maximum rows to return in the window. `0` is treated as "no explicit
    ///< limit" by the adapter's internal cap; callers should pass a bounded
    ///< value.
    std::size_t limit = 50;
};

/**
 * @brief One page of audit rows plus the total matching count, returned by
 * @ref IAdminAuditRepository::query.
 */
struct AdminAuditPage
{
    ///< The rows in this window, newest-first.
    std::vector<AdminAuditRecord> items;

    ///< Total number of rows matching the filter, ignoring offset/limit.
    std::size_t total = 0;
};

}  // namespace url_shortener::storage
