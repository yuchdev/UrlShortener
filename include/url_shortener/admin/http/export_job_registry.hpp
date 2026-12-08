#pragma once

#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/security/control_set.hpp"

namespace url_shortener
{
namespace admin
{

/**
 * @brief The outcome of an @ref ExportJobRegistry authorization check for a
 * `GET /admin/api/v1/exports/{id}` result read (D3, threat model T-219).
 *
 * Deliberately **binary**: the registry draws no observable distinction between
 * an id it never issued, an id owned by a different principal, and an id whose
 * recorded permission the caller's current role does not satisfy. Per the Task
 * 08.0 ruling (status.md, 2026-12-05) every id the caller is not entitled to
 * read must answer the SAME `404 not_found` so a caller cannot use the response
 * as an existence oracle (job ids are sequential). The route collapses every
 * @ref denied reason into one `404` and audits a values-free denied retrieval
 * row so an operator can still see probing.
 */
enum class ExportResultAccess
{
    ///< The caller is not entitled to read this id for ANY reason — unknown,
    ///< evicted, owned by another principal, or requiring a permission the
    ///< current role lacks. The route answers `404 not_found`
    ///< (indistinguishable across reasons) and audits a bounded, values-free
    ///< denied retrieval row.
    denied,

    ///< The current session's principal owns the id AND its current role
    ///< satisfies the recorded permission: the route proceeds to `job.get` and
    ///< returns the body.
    allowed
};

/**
 * @brief The outcome of @ref ExportJobRegistry::beginTerminalAudit: whether the
 * caller must append the one-shot completion/failure audit row (D4), or whether
 * the row is already settled or being written by a concurrent reader.
 *
 * The latch is **three-state** (none -> writing -> written) rather than a
 * single `bool` so the row is appended exactly once *and* only after a
 * **successful** append: a failed append reverts the latch to `none` (via
 * @ref ExportJobRegistry::settleTerminalAudit with `appended == false`) so the
 * next read retries the write, while the request answers fail-closed (no body)
 * meanwhile. @ref writing lets a second concurrent reader fail closed instead
 * of writing a duplicate row while the first reader's append is in flight.
 */
enum class TerminalAuditClaim
{
    ///< The id is unknown/evicted: there is nothing to audit. The caller treats
    ///< this as "settled" (the record is already gone; no row is owed).
    unknown,

    ///< The completion/failure row has already been durably appended by an
    ///< earlier terminal read. The caller writes no row and may return the
    ///< body.
    already_written,

    ///< Another reader claimed the latch and its append is in flight. The
    ///< caller must NOT write a duplicate row and must answer fail-closed (no
    ///< body) until that append settles.
    writing,

    ///< The caller now owns the write: it must append the row, then call
    ///< @ref ExportJobRegistry::settleTerminalAudit with the append's success.
    claimed
};

/**
 * @brief The admin-transport side table that records, per export job id, the
 * permission and owner needed to re-check a result read (D3, ADR 0004 §7
 * addendum, threat model T-219/T-230).
 *
 * `commands::JobRecord` carries no owner or required-permission field, and
 * adding one would change the command-layer contract every transport shares. To
 * keep the write gate end-to-end for raw-event exports **without** that
 * cross-transport change, each `POST /admin/api/v1/exports/{kind}` route
 * records here, at submit time, the returned `j-` id together with `{command,
 * required_permission, owner_principal}`. `GET /admin/api/v1/exports/{id}`
 * consults @ref authorize before it ever touches the job store.
 *
 * Ownership is the console **user principal**, not the session id: a user who
 * signs in again (a new session) must still read a job they started — signing
 * in again never orphans a running export. Authorization additionally re-checks
 * the recorded permission against the reader's **current** role, so a user
 * demoted to read-only after submitting an `export.events` job can no longer
 * read its raw result (and a disabled user, who holds no valid session, reaches
 * nothing).
 *
 * The registry also records the submitting command name and a three-state
 * terminal-audit latch so the admin `GET /exports/{id}` route can write the
 * values-free completion/failure audit row (D4) exactly once per job, carrying
 * the job id — auditing the reused `link.export` without touching that shared
 * command, and tying every completion/failure row to its job. The latch is only
 * marked written after a *successful* append, so a transient append failure
 * leaves the row owed and the next read retries it (fail-closed meanwhile); see
 * @ref beginTerminalAudit / @ref settleTerminalAudit.
 *
 * The table is bounded to @ref k_max_entries (the `JobRunner` retention bound,
 * 256) and evicts oldest-first, in step with the runner's own retention, so a
 * retained export body (threat model T-230) is reachable exactly while its
 * registry entry survives. An id the table does not hold is @ref
 * ExportResultAccess::not_found.
 *
 * Thread-safety: every method is serialized through an internal mutex. The
 * admin listener reaches the registry only on its own thread in this milestone,
 * but the guard keeps it safe if that ever changes.
 */
class ExportJobRegistry
{
public:
    ///< Maximum retained entries, matching the shipped `JobRunner`
    ///< `max_retained_jobs` default (256) so the ownership table evicts in step
    ///< with the runner's record retention (threat model T-230).
    static constexpr std::size_t k_max_entries = 256;

    /**
     * @brief Records the owner, required permission and command of a
     * newly-submitted export job (called by a `POST /exports/{kind}` route on
     * acceptance).
     *
     * A fresh id is appended to the eviction order; when the table exceeds
     * @ref k_max_entries the oldest entry is dropped. Re-recording an existing
     * id overwrites its owner/permission/command and resets its terminal-audit
     * latch but does not change its eviction position (export ids are unique
     * per submit, so this is only a defensive overwrite).
     * @param job_id The `j-`-prefixed job id returned by the submit; must be
     * non-empty.
     * @param command The submitting command name (`export.analytics`,
     * `export.events` or `link.export`), used as the `<command>.completed` /
     * `<command>.failed` audit action prefix. Not a secret; never an arg value.
     * @param required_permission The permission a later result read must
     * satisfy (`read` for `export.analytics`/`link.export`, `write` for
     * `export.events`).
     * @param owner_principal The submitting console user principal; a later
     * read is allowed only from the SAME principal (any session). Never logged.
     */
    void record(const std::string& job_id,
                const std::string& command,
                commands::Permission required_permission,
                const std::string& owner_principal);

    /**
     * @brief Re-checks whether a reader with @p principal and @p control_set
     * may read the result of export job @p job_id (D3).
     *
     * Returns @ref ExportResultAccess::allowed only when the id is known, the
     * recorded owner principal equals @p principal (so signing in again — a new
     * session with the same principal — still reads the job), AND the reader's
     * **current** role satisfies the recorded permission (so a demotion to
     * read-only revokes access to a raw-event result). Every other case —
     * unknown id, foreign principal, or an insufficient role — returns
     * @ref ExportResultAccess::denied, indistinguishably, so the route answers
     * one uniform `404` and no existence oracle leaks.
     * @param job_id The id from the request path.
     * @param control_set The reader's current role.
     * @param principal The reader's current console user principal.
     * @return @ref ExportResultAccess::allowed or @ref
     * ExportResultAccess::denied.
     */
    ExportResultAccess authorize(const std::string& job_id,
                                 ControlSet control_set,
                                 const std::string& principal) const;

    /**
     * @brief Begins the one-shot terminal-audit write for @p job_id (D4),
     * transitioning the latch `none -> writing` under the registry mutex and
     * returning whether the caller now owns the append.
     *
     * The first caller to observe a job in a terminal state transitions the
     * latch to `writing`, receives the recorded command name (for the
     * `<command>.completed` / `.failed` action) and must append the row then
     * call
     * @ref settleTerminalAudit. A concurrent reader that finds the latch
     * `writing` gets @ref TerminalAuditClaim::writing and must fail closed (no
     * body); a reader that finds it `written` gets
     * @ref TerminalAuditClaim::already_written and may return the body. Must be
     * called only after an @ref authorize returned
     * @ref ExportResultAccess::allowed for the same caller.
     *
     * This does **not** mark the row written: the latch is only advanced to
     * `written` by @ref settleTerminalAudit with `appended == true`, so a
     * failed append (which reverts it to `none`) is retried on the next read.
     * This is the fix for the close-review L1 fail-open: the latch is never
     * consumed by an append that then fails.
     * @param job_id The id from the request path.
     * @param[out] command_out Receives the recorded command name when the
     * result is @ref TerminalAuditClaim::claimed; left untouched otherwise.
     * Must be non-null.
     * @return @ref TerminalAuditClaim::claimed when the caller must write the
     * row (and then settle), @ref TerminalAuditClaim::writing when another
     * reader is mid-append, @ref TerminalAuditClaim::already_written when the
     * row is already durable, or @ref TerminalAuditClaim::unknown when the id
     * is unknown/evicted.
     */
    TerminalAuditClaim beginTerminalAudit(const std::string& job_id,
                                          std::string* command_out);

    /**
     * @brief Settles a terminal-audit write started by @ref beginTerminalAudit:
     * marks the latch `written` on a successful append, or reverts it to `none`
     * on a failed append so the next read retries the row.
     *
     * A no-op unless the latch is currently `writing` (so a double-settle, or a
     * settle for an evicted id, cannot corrupt the state). Must be called by
     * the same caller that received @ref TerminalAuditClaim::claimed, exactly
     * once, after its append attempt.
     * @param job_id The id from the request path.
     * @param appended `true` when the audit row was durably appended (latch ->
     * `written`); `false` when the append failed (latch -> `none`, retried next
     * read).
     */
    void settleTerminalAudit(const std::string& job_id, bool appended);

    /**
     * @brief The number of entries currently retained (for
     * tests/observability).
     * @return The current table size (`<= k_max_entries`).
     */
    std::size_t size() const;

private:
    /**
     * @brief Three-state terminal-audit latch for one job (D4).
     *
     * `none` -> `writing` (a reader claimed the append) -> `written` (the
     * append succeeded). A failed append reverts `writing` -> `none` so the
     * next read retries the row; the row is thus appended exactly once and only
     * after a successful write (close-review L1 fix).
     */
    enum class TerminalAuditState
    {
        ///< No completion/failure row has been written and none is in flight.
        none,

        ///< A reader has claimed the write and its append is in flight; a
        ///< concurrent reader must fail closed rather than duplicate the row.
        writing,

        ///< The completion/failure row has been durably appended; later polls
        ///< write nothing and may return the body.
        written
    };

    /**
     * @brief One recorded export job's ownership stamp.
     */
    struct Entry
    {
        ///< The permission a result read must satisfy, re-checked against the
        ///< reader's CURRENT role (not the role captured at submit).
        commands::Permission required_permission = commands::Permission::read;

        ///< The submitting console user principal; the only principal (across
        ///< any of their sessions) allowed to read this job.
        std::string owner_principal;

        ///< The submitting command name; the `<command>.completed`/`.failed`
        ///< audit action prefix. Not a secret, never an argument value.
        std::string command;

        ///< Three-state terminal-audit latch (D4): advanced to `written` only
        ///< after a successful append, so repeated polls of a terminal job
        ///< never duplicate the row and a failed append is retried on the next
        ///< read.
        TerminalAuditState terminal_audit = TerminalAuditState::none;
    };

    ///< Guards @ref entries_ and @ref order_.
    mutable std::mutex mutex_;

    ///< id -> ownership stamp.
    std::unordered_map<std::string, Entry> entries_;

    ///< Insertion order for oldest-first eviction, in step with the runner.
    std::deque<std::string> order_;
};

/**
 * @brief RAII settler for a claimed terminal-audit write (close-review N2).
 *
 * After @ref ExportJobRegistry::beginTerminalAudit returns
 * @ref TerminalAuditClaim::claimed, the row is built and appended between the
 * claim and the matching @ref ExportJobRegistry::settleTerminalAudit. That work
 * includes non-`noexcept` string operations; if any of them throws
 * (realistically only `std::bad_alloc`), the latch would be left pinned at
 * `writing` forever and every later read of that job would get a permanent
 * `503` (fail-closed, but a permanent availability loss for that one id).
 *
 * This guard closes that window: construct it immediately after a `claimed`
 * result; call @ref markAppended with the append's success before the normal
 * return. On destruction it settles the latch with the last value given to
 * @ref markAppended (default `false`). So on the normal path it settles
 * `true`/`false` exactly as the append reported, and on an exception between
 * the claim and @ref markAppended it settles `false` — reverting the latch to
 * `none` so the owner's next read re-claims and retries (a transient, retryable
 * `503` instead of a permanently pinned one).
 *
 * Idempotent against the registry's own three-state check:
 * @ref ExportJobRegistry::settleTerminalAudit is a no-op unless the latch is
 * currently `writing`, so settling `true` on the normal path (advancing to
 * `written`) makes the destructor's settle a harmless no-op.
 *
 * Lifetime: borrows the @ref ExportJobRegistry by reference; it must outlive
 * the guard (it always does — the registry is process-lifetime).
 */
class TerminalAuditGuard
{
public:
    /**
     * @brief Captures the registry and job id for the claimed write.
     * @param registry The registry whose latch to settle on destruction; must
     * outlive this guard.
     * @param job_id The claimed job id (copied).
     */
    TerminalAuditGuard(ExportJobRegistry& registry, std::string job_id)
        : registry_(registry)
        , job_id_(std::move(job_id))
    {
    }

    /**
     * @brief Settles the latch with the recorded append outcome.
     *
     * Reverts `writing -> none` when @ref markAppended was never called or was
     * last called with `false` (append failed / exception before it); advances
     * `writing -> written` when it was last called with `true`.
     */
    ~TerminalAuditGuard() { registry_.settleTerminalAudit(job_id_, appended_); }

    TerminalAuditGuard(const TerminalAuditGuard&) = delete;
    TerminalAuditGuard& operator=(const TerminalAuditGuard&) = delete;
    TerminalAuditGuard(TerminalAuditGuard&&) = delete;
    TerminalAuditGuard& operator=(TerminalAuditGuard&&) = delete;

    /**
     * @brief Records the append outcome the destructor will settle with.
     * @param appended `true` when the audit row was durably appended, `false`
     * otherwise.
     */
    void markAppended(bool appended) { appended_ = appended; }

private:
    ///< The registry to settle against; borrowed, not owned.
    ExportJobRegistry& registry_;

    ///< The claimed job id.
    std::string job_id_;

    ///< The last-recorded append outcome; defaults `false` so an exception
    ///< before @ref markAppended reverts the latch for retry.
    bool appended_ = false;
};

}  // namespace admin
}  // namespace url_shortener
