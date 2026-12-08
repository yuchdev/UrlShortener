#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "url_shortener/commands/audit.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/storage/i_admin_audit_repository.hpp"

namespace url_shortener::admin
{

/**
 * @brief Builds the shared de-duplication key for a rate-bounded transport
 * audit event (ADR 0004 §8, threat model T-144/CWE-770).
 *
 * The one place the bounded-audit key is constructed, used by **both**
 * `AdminAuthService` (throttled-login rows) and `AdminSessionMiddleware`
 * (`permission_denied` rows) so the two layers key the dedup map identically.
 * The peer identity in the key is the HMAC @p peer_hash when available, falling
 * back to the raw @p peer_raw string when hashing is disabled (empty salt) — so
 * even without a salt the key still distinguishes peers and bounds the row
 * rate, rather than collapsing every peer onto one empty key.
 *
 * On the loopback admin listener every session shares one peer address, so a
 * peer-only key would let one principal's bounded row suppress another's within
 * a window. @p subject carries the principal that owns the event — the
 * validated session's user for a `permission_denied` row, the identity
 * `target_type` for a read-audit row — so the bound becomes per-(peer,
 * subject[, reason]) rather than per-peer. @p subject is empty for genuinely
 * subject-less events (an unauthenticated deny, a throttled login): those stay
 * peer-keyed so an anonymous flood remains bounded per peer (D2).
 *
 * @param event The event prefix (e.g. `"denied"` or `"login.throttled"`).
 * @param peer_hash The hashed peer (`source_ip_hash`); preferred when
 * non-empty.
 * @param peer_raw The raw peer label (e.g. an IP string, or a session id for a
 * read-audit row); used only when @p peer_hash is empty. Never persisted — it
 * exists only to key the in-memory dedup map.
 * @param reason Optional fixed deny reason / action appended as the final
 * segment; empty omits it.
 * @param subject Optional per-principal discriminator inserted between the peer
 * and the reason (e.g. the session user, or an identity target type); empty
 * omits it, preserving the historical peer-only key shape. Never attacker free
 * text (a canonical username or a fixed target-type token, neither of which
 * contains a `:`).
 * @return The composed key `event:(peer_hash|peer_raw)[:subject][:reason]`.
 */
std::string boundedAuditDedupKey(const std::string& event,
                                 const std::string& peer_hash,
                                 const std::string& peer_raw,
                                 const std::string& reason,
                                 const std::string& subject = {});

/**
 * @brief Builds the bounded-audit dedup key for a session-scoped READ-audit row
 * (the identity read-audit and the audit-of-audit `audit.read` row), keyed on
 * the session id rather than a peer (ADR 0004 §8, D2).
 *
 * These read-audit rows are bounded per session — not per peer — because on the
 * loopback admin listener every session shares `127.0.0.1`; a peer-only key
 * would let one session's row suppress another's. This wrapper puts the @p
 * session_id in the key's identity slot explicitly (so the call site does not
 * look like it is mis-passing a session id as a peer) and threads @p subject
 * (e.g. an identity `target_type`) and @p action through so distinct
 * targets/commands from one session are counted separately.
 * @param event The event prefix (`"identity_read"` / `"audit.read"`).
 * @param session_id The validated session id; the key's identity slot. Never a
 * peer address, never persisted — it only keys the in-memory dedup map.
 * @param subject A per-target discriminator (an identity `target_type`), or
 * empty.
 * @param action The command name, or empty when the event alone is specific
 * enough (`audit.read`).
 * @return The composed dedup key.
 */
std::string sessionReadAuditDedupKey(const std::string& event,
                                     const std::string& session_id,
                                     const std::string& subject,
                                     const std::string& action);

/**
 * @brief The admin runtime's `commands::IAuditSink`: persists every mutating
 * command's audit line into the unified `admin_audit_log` trail (ADR 0004 §8,
 * threat model R16/T-144).
 *
 * Installed by `build_command_runtime` in place of the default
 * `commands::LoggerAuditSink` **only** when the admin runtime bundle is present
 * (public runtimes keep the logger sink). The command registry already emits
 * one `commands::AuditRecord` per mutating command, so every `user.*`, admin
 * `link.disable`/`update`, and `export.*` attempt is audited with no extra call
 * sites. The same sink also records transport auth events
 * (login/logout/denied) via @ref recordTransportEvent, so the one trail has a
 * single writer type.
 *
 * Failure semantics (best-effort-but-never-silent, T-144): the mutation has
 * already committed when @ref record runs, so a failed audit `append` never
 * fails the command - but it is **never silently dropped** either: it is logged
 * with the stable `admin_audit_write_failed` marker (control-byte-stripped
 * fields, CWE-117) and increments @ref failure_count for tests/observability.
 * `record` is `noexcept` and swallows every exception (defense in depth).
 *
 * Secrets rule (contract C6): a persisted row carries no argument values and no
 * secrets. The command `AuditRecord` already excludes argument values; command
 * rows have null `source_ip_hash`/`request_id`/`target_type`.
 *
 * Lifetime: borrows the @ref storage::IAdminAuditRepository by reference for
 * its whole lifetime; the repository must outlive this sink (and the registry
 * that holds the sink).
 *
 * Threading: @ref record and @ref recordTransportEvent may run on the admin
 * thread only in this milestone (the admin runtime is confined to the admin
 * listener thread); the underlying repository is itself internally
 * synchronized, and @ref failure_count is atomic, so the sink is safe to call
 * concurrently.
 */
class PersistentAuditSink final : public commands::IAuditSink
{
public:
    /**
     * @brief Constructs the sink around a repository and a logger.
     * @param repository The audit trail to append to; not owned, must outlive
     * this sink.
     * @param logger The logger for the `admin_audit_write_failed` failure
     * marker; copied and owned by value (typically `Logger("admin_audit")`).
     * @param now Epoch-seconds clock used to stamp command rows; defaults to
     * the system clock. Injected by tests for determinism. Must not throw.
     */
    PersistentAuditSink(storage::IAdminAuditRepository& repository,
                        observability::Logger logger,
                        std::function<std::int64_t()> now = {});

    /**
     * @brief Persists one mutating-command audit line (see
     * @ref commands::IAuditSink::record).
     *
     * Maps `AuditRecord{principal->console_user, transport, command->action,
     * target->target_id, outcome->result}`; `source_ip_hash`/`request_id`/
     * `target_type` stay null (the command layer carries none). `metadata_json`
     * records the supplied argument NAMES as `{"fields":[...]}` (never values,
     * C6), so a reviewer can tell a disable from a tag edit. Never throws; an
     * append failure is logged + counted, never propagated.
     * @param record The command audit line; already value-free (C6).
     */
    void record(const commands::AuditRecord& record) noexcept override;

    /**
     * @brief Persists one transport auth event (login/logout/denied) into the
     * same trail (ADR 0004 §8).
     *
     * The caller builds a fully-populated @ref storage::AdminAuditRecord
     * (including `source_ip_hash` from the HMAC hasher and any `metadata_json`
     * built via @ref buildMetadataJson). Never throws; an append failure is
     * logged + counted, never propagated.
     * @param record The transport audit row; must carry no secret or raw IP.
     * @return `true` when the row was durably appended; `false` when the append
     * failed (already logged + counted). Most callers ignore the result (the
     * row is best-effort); the terminal-export-audit path uses it to decide
     * whether the completion/failure row is settled or must be retried (L1
     * fix).
     */
    bool recordTransportEvent(const storage::AdminAuditRecord& record) noexcept;

    /**
     * @brief Persists a transport event at most once per (@p dedup_key, time
     * window), so an unauthenticated flood cannot grow the trail (T-144,
     * CWE-770).
     *
     * Used for throttled-login and middleware deny events: the window bucket is
     * `record.occurred_at / window_seconds`; the first event for a
     * `(dedup_key, bucket)` is appended and the rest within that bucket are
     * dropped. The dedup map is bounded (cleared when it grows past an internal
     * cap) so it cannot itself be a memory-DoS vector. Never throws.
     * @param record The transport audit row (value-free, hashed peer).
     * @param dedup_key A stable per-source key (e.g. the peer `source_ip_hash`
     * plus the reason), never attacker free text.
     * @param window_seconds The de-duplication window in seconds; `<= 0` is
     * treated as `1`.
     */
    void recordTransportEventBounded(const storage::AdminAuditRecord& record,
                                     const std::string& dedup_key,
                                     std::int64_t window_seconds) noexcept;

    /**
     * @brief Number of audit `append` calls that failed since construction.
     * @return The monotonic failure counter (0 when every append has
     * succeeded). Exposed for tests and observability (T-144).
     */
    std::uint64_t failure_count() const noexcept;

    /**
     * @brief Builds a compact JSON object from value-free key/value pairs using
     * the sanctioned `core/utils.hpp` JSON helpers (T-144).
     *
     * Every key and value is JSON-escaped and control-byte-stripped, so a
     * hostile value cannot break the object or forge a log/row. The result is
     * `{}` for an empty input.
     * @param fields Ordered key/value pairs; must contain no secrets or
     * argument values.
     * @return A valid JSON object string.
     */
    static std::string buildMetadataJson(
        const std::vector<std::pair<std::string, std::string>>& fields);

private:
    /**
     * @brief Appends a row, logging + counting a failure; never throws.
     * @param record The row to append.
     * @return `true` when the repository accepted the row; `false` when the
     * append failed or threw (already logged + counted).
     */
    bool appendRow(const storage::AdminAuditRecord& record) noexcept;

    ///< The unified audit trail; not owned, must outlive this sink.
    storage::IAdminAuditRepository& repository_;

    ///< Logger for the failure marker; owned by value.
    observability::Logger logger_;

    ///< Epoch-seconds clock for command-row timestamps; never null after
    ///< construction (a null argument is replaced with the system clock).
    std::function<std::int64_t()> now_;

    ///< Count of failed appends since construction (T-144 observability).
    std::atomic<std::uint64_t> failures_ {0};

    ///< Guards @ref dedup_ for @ref recordTransportEventBounded.
    std::mutex dedup_mutex_;

    ///< Last emitted window bucket per de-duplication key; bounds throttled /
    ///< deny-event rows to one per key per window. Cleared when it grows past
    ///< an internal cap so it is not itself a memory-DoS vector.
    std::unordered_map<std::string, std::int64_t> dedup_;
};

}  // namespace url_shortener::admin
