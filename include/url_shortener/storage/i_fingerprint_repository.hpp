#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "url_shortener/storage/i_visitor_profile_repository.hpp"

namespace url_shortener
{
namespace storage
{

/**
 * @brief One stored fingerprint summary row (ADR 0004 §12, Task 05.0 subtask
 * 02).
 *
 * Coarse/surrogate-only on the read path: the view serializer emits the
 * surrogate @ref id and @ref visitor_profile_id and the coarse display fields,
 * **never** @ref fingerprint_hash / @ref visitor_id_hash (T-168). The two HMAC
 * join keys are carried here only for Task 06.0's `Upsert` write path and are
 * **not** populated by the read methods (`List`/`GetById` never SELECT them),
 * so a view can never accidentally surface one. `current_risk_*` /
 * `redirect_count` are written only by Task 06.0's tracking pipeline and read
 * `0`/`low` until then (T-180). No raw fingerprint component
 * (canvas/audio/font/WebGL) is ever stored on this row.
 */
struct FingerprintRecord
{
    ///< Opaque surrogate id (lowercase 32-hex; @ref isValidIdentityId). The
    ///< only fingerprint identifier a response emits.
    std::string id;

    ///< Surrogate id of the owning visitor profile (may be empty).
    std::string visitor_profile_id;

    ///< Fingerprint provider label (e.g. `fingerprint_pro`/`thumbmark`/`noop`).
    std::string provider;

    ///< Provider confidence in `[0,1]`.
    double confidence = 0.0;

    ///< First time this fingerprint was seen, UTC epoch seconds.
    long long first_seen_at = 0;

    ///< Most recent time this fingerprint was seen, UTC epoch seconds.
    long long last_seen_at = 0;

    ///< Redirects attributed to this fingerprint.
    std::uint64_t redirect_count = 0;

    ///< Current coarse risk score (`0..100`), written by Task 06.0.
    std::uint32_t current_risk_score = 0;

    ///< Current coarse risk level (`low`/`medium`/`high`/`critical`); `low`
    ///< until Task 06.0 populates it.
    std::string current_risk_level = "low";

    ///< The current risk-reason codes (a subset of the fixed 16 snake_case
    ///< `fingerprint::RiskReason` labels; migration 008), written by Task
    ///< 06.0's tracking pipeline from the `SuspicionAnalyzer` output and
    ///< surfaced by `fingerprint.get` as `risk_reasons[]`. Empty until a
    ///< fingerprint is scored. Persisted as a compact comma-separated list and
    ///< never settable by a client field (T-180); populated by
    ///< `GetById`/`List`, not by the write-path hash lookups.
    std::vector<std::string> risk_reasons;

    ///< **Write-path only (Task 06.0's `Upsert`).** The HMAC join key over the
    ///< normalized fingerprint value; a server-side unique key that never
    ///< enters a view and is never populated by a read (T-168).
    std::string fingerprint_hash;

    ///< **Write-path only (Task 06.0's `Upsert`).** The HMAC of the owning
    ///< visitor id; a server-side join key, never in a view, never read back.
    std::string visitor_id_hash;
};

/**
 * @brief One normalized, length-bounded fingerprint signal
 * (`fingerprint_signal` row; ADR 0004 §12, ruling 5).
 *
 * A signal is a coarse/summarized attribute selected from a fixed `signal_name`
 * allowlist by Task 06.0's `FingerprintNormalizer` (the allowlist is enforced
 * at the write boundary, not here); **no** free-form component blob (raw
 * canvas/ audio/font/WebGL hash or provider raw JSON) is ever stored. The read
 * surface returns these as `{name, value}` pairs in the `fingerprint.get`
 * detail.
 */
struct FingerprintSignal
{
    ///< The allowlisted signal name (e.g. `browser_family`, `bot`, `vpn`).
    std::string name;

    ///< The normalized, length-bounded signal value (never a raw component).
    std::string value;
};

/**
 * @brief The `sort_by` fields the `fingerprint.list` allowlist accepts (ADR
 * 0004 §6; the command validates the wire token against this set).
 */
enum class FingerprintSortBy
{
    ///< Order by `last_seen_at` (the default).
    last_seen_at,

    ///< Order by `first_seen_at`.
    first_seen_at,

    ///< Order by `redirect_count`.
    redirect_count,

    ///< Order by `current_risk_score`.
    current_risk_score,

    ///< Order by `confidence`.
    confidence
};

/**
 * @brief A validated `fingerprint.list` query: paging, a fixed sort, and
 * exact-match enumerated filters only (ADR 0004 §6; threat model T-170).
 *
 * There is **no** free-text `q` and no `LIKE`/prefix on any column; the only
 * filters are the optional exact `provider` and `risk_level`. All predicates
 * are bound parameters in the SQL adapter.
 */
struct FingerprintListQuery
{
    ///< Rows to skip (offset paging; the command caps the page at 500).
    std::size_t offset = 0;

    ///< Maximum rows to return (1..500; the command clamps it).
    std::size_t limit = 50;

    ///< Sort field (default `last_seen_at`).
    FingerprintSortBy sort_by = FingerprintSortBy::last_seen_at;

    ///< `true` for descending order (the default), `false` for ascending.
    bool descending = true;

    ///< Optional exact-match `provider` filter; empty means no filter.
    std::string provider;

    ///< Optional exact-match `current_risk_level` filter; empty means no
    ///< filter.
    std::string risk_level;
};

/**
 * @brief One page of fingerprint summaries plus the pre-paging total.
 */
struct FingerprintListPage
{
    ///< The requested window of fingerprint rows.
    std::vector<FingerprintRecord> items;

    ///< Total matching rows before paging.
    std::uint64_t total = 0;
};

/**
 * @brief A related fingerprint-regeneration event for
 * `fingerprint.related{relation=regenerations}`.
 */
struct RelatedRegeneration
{
    ///< Regeneration-event time, UTC epoch seconds.
    long long occurred_at = 0;
};

/**
 * @brief Which relation a `fingerprint.related` read traverses (ADR 0004 §6;
 * each relation is a fixed literal route sub-path, never a captured variable).
 */
enum class FingerprintRelation
{
    ///< Recent `tracking_event` rows for the fingerprint.
    events,

    ///< `ip_address` rows the fingerprint was seen from.
    ips,

    ///< `fingerprint_regeneration_event` rows for the fingerprint.
    regenerations
};

/**
 * @brief One page of `fingerprint.related` rows: exactly one of the typed
 * vectors is filled (per the requested @ref FingerprintRelation), plus the
 * pre-paging total.
 */
struct FingerprintRelatedPage
{
    ///< Filled when the relation is @ref FingerprintRelation::events.
    std::vector<RelatedEvent> events;

    ///< Filled when the relation is @ref FingerprintRelation::ips.
    std::vector<RelatedIp> ips;

    ///< Filled when the relation is @ref FingerprintRelation::regenerations.
    std::vector<RelatedRegeneration> regenerations;

    ///< Total matching related rows before paging.
    std::uint64_t total = 0;
};

/**
 * @brief Storage port for the `fingerprint.*` read surface and Task 06.0's
 * write path (ADR 0004 §6/§12, Task 05.0 subtask 02).
 *
 * Reached only through the typed, masked `fingerprint.*` commands (Admin-only);
 * never through the generic `db.rows` browser (the identity tables are in
 * `k_forbidden_names` and no identity `ITableSource` is registered). Hash-only:
 * no read method returns a `*_hash` value or a raw component. Expected failures
 * use the `bool` + `*error` convention and never throw; an empty/pre-06.0
 * database is a zero-state success. Two adapters implement it (in-memory, SQL)
 * and pass the shared contract suite. The SQL adapter binds every value and
 * uses fixed-literal `ORDER BY`/`GROUP BY` (T-170/T-172).
 */
class IFingerprintRepository
{
public:
    /**
     * @brief Virtual destructor; implementations may be destroyed through a
     * base pointer.
     */
    virtual ~IFingerprintRepository() = default;

    /**
     * @brief Lists fingerprint summaries for @p query (paged, sorted,
     * exact-match filtered).
     * @param query The validated list query (paging + fixed sort + optional
     * exact `provider`/`risk_level`).
     * @param[out] out Receives the page on success; cleared then filled. Must
     * be non-null; left unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success (including an empty zero-state); `false` only
     * on a backend failure or when @p out is null.
     */
    virtual bool List(const FingerprintListQuery& query,
                      FingerprintListPage* out,
                      std::string* error) = 0;

    /**
     * @brief Reads one fingerprint by its surrogate @p id (the hash columns are
     * never read into @p out).
     * @param id The opaque surrogate id (already grammar-validated by the
     * caller).
     * @param[out] out Receives the record when found; must be non-null.
     * @param[out] found Receives `true` when a row exists, `false` when not;
     * must be non-null. Only meaningful when the call returns `true`.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on a successful read (whether or not a row was found);
     * `false` only on a backend failure or a null @p out / @p found.
     */
    virtual bool GetById(const std::string& id,
                         FingerprintRecord* out,
                         bool* found,
                         std::string* error) = 0;

    /**
     * @brief Lists the allowlisted signals recorded for fingerprint @p id (for
     * the `fingerprint.get` detail).
     * @param id The fingerprint's surrogate id.
     * @param[out] out Receives the signals (empty when none recorded); cleared
     * then filled. Must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success (including an empty zero-state); `false` only
     * on a backend failure or when @p out is null.
     */
    virtual bool ListSignals(const std::string& id,
                             std::vector<FingerprintSignal>* out,
                             std::string* error) = 0;

    /**
     * @brief Lists the rows related to fingerprint @p id by @p relation
     * (paged).
     * @param id The fingerprint's surrogate id.
     * @param relation Which relation to traverse (events/ips/regenerations).
     * @param offset Rows to skip.
     * @param limit Maximum rows to return.
     * @param[out] out Receives the page (only the matching typed vector
     * filled); cleared then filled. Must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success (including an empty zero-state); `false` only
     * on a backend failure or when @p out is null.
     */
    virtual bool ListRelated(const std::string& id,
                             FingerprintRelation relation,
                             std::size_t offset,
                             std::size_t limit,
                             FingerprintRelatedPage* out,
                             std::string* error) = 0;

    /**
     * @brief Inserts or replaces a fingerprint row (Task 06.0's writer).
     *
     * Present so the schema owner (Task 05.0) pins the write contract; the
     * `fingerprint.*` read commands never invoke it. The record's surrogate
     * @ref FingerprintRecord::id must be a valid identity id, and its
     * @ref FingerprintRecord::fingerprint_hash is the unique server-side join
     * key.
     * @param record The row to upsert (including the server-side hash columns).
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure or an invalid id.
     */
    virtual bool Upsert(const FingerprintRecord& record,
                        std::string* error) = 0;

    /**
     * @brief Inserts or replaces one normalized signal for a fingerprint,
     * **upserting on `(fingerprint_id, signal.name)`** so the latest value wins
     * (Task 06.0's writer).
     *
     * A fingerprint keeps exactly **one** row per signal name: re-posting a
     * fingerprint's signals (every tracking event of the fingerprint carries
     * the full normalized set) overwrites the stored value and refreshes
     * @p created_at rather than accumulating a duplicate row — so a fingerprint
     * seen N times still lists each signal once (the Task 06.0 defect: the
     * writer previously appended the full set per event, returning N copies).
     * The caller (Task 06.0's `FingerprintNormalizer`) is responsible for the
     * `signal_name` allowlist and the value bound; this method stores what it
     * is given.
     * @param fingerprint_id The owning fingerprint's surrogate id.
     * @param signal The normalized `{name, value}` signal (its `name` is the
     * upsert key within the fingerprint).
     * @param created_at The signal's creation/refresh time, UTC epoch seconds
     * (used by the identity retention job, which ages `fingerprint_signal` rows
     * by it; the upsert advances it to the latest sighting).
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure or an invalid id.
     */
    virtual bool AppendSignal(const std::string& fingerprint_id,
                              const FingerprintSignal& signal,
                              long long created_at,
                              std::string* error) = 0;

    /**
     * @brief Records a fingerprint-regeneration event (Task 06.0's writer).
     * @param visitor_profile_id The owning visitor profile's surrogate id.
     * @param fingerprint_id The fingerprint's surrogate id (may be empty).
     * @param occurred_at Event time, UTC epoch seconds.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure.
     */
    virtual bool RecordRegeneration(const std::string& visitor_profile_id,
                                    const std::string& fingerprint_id,
                                    long long occurred_at,
                                    std::string* error) = 0;

    /**
     * @brief Resolves an existing fingerprint row by its unique server-side
     * HMAC join key (Task 06.0's writer; **not** a read-command surface).
     *
     * Lets the tracking worker reconcile the stable surrogate id (and the
     * owning `visitor_profile_id` + pre-event counters) for a fingerprint it
     * has already HMAC-hashed, so two posts carrying the same raw fingerprint
     * value collide onto the **same** row (via the server HMAC, never a
     * client-asserted key; G1 / T-206). Unlike the `*_hash`-stripping read
     * methods, @p out may carry the server-side join keys because this is the
     * write path; no console read ever calls it.
     * @param fingerprint_hash The HMAC join key (`IdentityHasher::hash`); empty
     * is rejected.
     * @param[out] out Receives the full row (including surrogate id, visitor
     * id, counters) when found; must be non-null. Left unmodified when not
     * found.
     * @param[out] found Receives `true` when a row exists, `false` when not;
     * must be non-null. Only meaningful when the call returns `true`.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on a successful lookup (whether or not a row was found);
     * `false` only on a backend failure, an empty @p fingerprint_hash, or a
     * null
     * @p out / @p found.
     */
    virtual bool GetByFingerprintHash(const std::string& fingerprint_hash,
                                      FingerprintRecord* out,
                                      bool* found,
                                      std::string* error) = 0;

    /**
     * @brief Resolves the `visitor_profile_id` linked to **any** fingerprint
     * row carrying @p visitor_id_hash (Task 06.0's writer; not a read-command
     * surface).
     *
     * The visitor's HMAC join key lives on the `fingerprint` rows (there is no
     * hash column on `visitor_profile`), so the worker resolves an existing
     * visitor profile for a new fingerprint of a known visitor through this
     * lookup; when nothing is found it mints a new visitor profile. Returns the
     * first matching row's `visitor_profile_id` (deterministic per backend;
     * all fingerprints of one visitor share it).
     * @param visitor_id_hash The visitor HMAC join key; empty is rejected.
     * @param[out] out_visitor_id Receives the linked visitor surrogate id when
     * found; must be non-null. Set to empty when not found. (A found row whose
     * `visitor_profile_id` is itself empty reports `found=true` with an empty
     * id.)
     * @param[out] found Receives `true` when a matching fingerprint exists,
     * `false` when not; must be non-null.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on a successful lookup (found or not); `false` only on a
     * backend failure, an empty @p visitor_id_hash, or a null out param.
     */
    virtual bool FindVisitorIdByVisitorHash(const std::string& visitor_id_hash,
                                            std::string* out_visitor_id,
                                            bool* found,
                                            std::string* error) = 0;
};

}  // namespace storage
}  // namespace url_shortener
