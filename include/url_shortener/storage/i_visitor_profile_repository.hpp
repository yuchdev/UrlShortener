#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace url_shortener
{
namespace storage
{

/**
 * @brief One stored visitor-profile summary row (ADR 0004 §12).
 *
 * Hash-only: the row carries **no** raw client id — the per-visitor HMAC
 * (`visitor_id_hash`) lives on the joined `fingerprint` rows and never leaves
 * the server. Every identifier surfaced to a console is the opaque surrogate
 * @ref id. `current_risk_*` / `*_count` / `regeneration_attempt_count` are
 * written only by Task 06.0's tracking pipeline and read `0`/`low` until then
 * (T-180).
 */
struct VisitorProfileRecord
{
    ///< Opaque surrogate id (lowercase 32-hex; @ref isValidIdentityId). The
    ///< only cross-reference identifier a response emits for this row.
    std::string id;

    ///< Surrogate id of the profile's primary fingerprint, or empty when none
    ///< is designated yet.
    std::string primary_fingerprint_id;

    ///< First time this visitor was seen, UTC epoch seconds.
    long long first_seen_at = 0;

    ///< Most recent time this visitor was seen, UTC epoch seconds.
    long long last_seen_at = 0;

    ///< Redirects attributed to this visitor.
    std::uint64_t redirect_count = 0;

    ///< Distinct fingerprints known for this visitor.
    std::uint64_t known_fingerprint_count = 0;

    ///< Distinct IPs known for this visitor.
    std::uint64_t known_ip_count = 0;

    ///< Fingerprint-regeneration attempts attributed to this visitor.
    std::uint64_t regeneration_attempt_count = 0;

    ///< Current coarse risk score (`0..100`), written by Task 06.0.
    std::uint32_t current_risk_score = 0;

    ///< Current coarse risk level (`low`/`medium`/`high`/`critical`), written
    ///< by Task 06.0; `low` until then.
    std::string current_risk_level = "low";
};

/**
 * @brief The `sort_by` fields the `visitor.list` allowlist accepts (ADR 0004
 * §6; the command validates the wire token against this set).
 */
enum class VisitorSortBy
{
    ///< Order by `last_seen_at` (the default).
    last_seen_at,

    ///< Order by `first_seen_at`.
    first_seen_at,

    ///< Order by `redirect_count`.
    redirect_count,

    ///< Order by `current_risk_score`.
    current_risk_score
};

/**
 * @brief A validated `visitor.list` query: paging, a fixed sort, and
 * exact-match enumerated filters only (ADR 0004 §6; threat model T-170).
 *
 * There is **no** free-text `q` and no `LIKE`/prefix on any column; the only
 * filter is the optional exact `risk_level`. All predicates are bound
 * parameters in the SQL adapter.
 */
struct VisitorListQuery
{
    ///< Rows to skip (offset paging; the command caps the page at 500).
    std::size_t offset = 0;

    ///< Maximum rows to return (1..500; the command clamps it).
    std::size_t limit = 50;

    ///< Sort field (default `last_seen_at`).
    VisitorSortBy sort_by = VisitorSortBy::last_seen_at;

    ///< `true` for descending order (the default), `false` for ascending.
    bool descending = true;

    ///< Optional exact-match `current_risk_level` filter; empty means no
    ///< filter.
    std::string risk_level;
};

/**
 * @brief One page of visitor-profile summaries plus the pre-paging total.
 */
struct VisitorListPage
{
    ///< The requested window of visitor-profile rows.
    std::vector<VisitorProfileRecord> items;

    ///< Total matching rows before paging.
    std::uint64_t total = 0;
};

/**
 * @brief A related fingerprint summary for
 * `visitor.related{relation=fingerprints}`.
 *
 * Carries only the surrogate @ref id and coarse display fields — never
 * `fingerprint_hash`/`visitor_id_hash` or any raw component (T-168).
 */
struct RelatedFingerprint
{
    ///< Opaque surrogate fingerprint id.
    std::string id;

    ///< Fingerprint provider label (e.g. `fingerprint_pro`/`thumbmark`/`noop`).
    std::string provider;

    ///< Provider confidence in `[0,1]`.
    double confidence = 0.0;

    ///< Most recent time this fingerprint was seen, UTC epoch seconds.
    long long last_seen_at = 0;

    ///< Coarse risk level of the fingerprint.
    std::string current_risk_level = "low";
};

/**
 * @brief A related IP summary for `visitor.related{relation=ips}`.
 *
 * Carries only the surrogate @ref id and the coarse display network
 * (`ip_coarse`) — never `ip_hash` or a raw address (T-168/T-169).
 */
struct RelatedIp
{
    ///< Opaque surrogate IP id.
    std::string id;

    ///< Coarse display network (IPv4 `/24`, IPv6 `/48`).
    std::string ip_coarse;

    ///< Most recent time this IP was seen, UTC epoch seconds.
    long long last_seen_at = 0;

    ///< Coarse risk level of the IP.
    std::string current_risk_level = "low";
};

/**
 * @brief A related tracking event for `visitor.related{relation=events}`.
 *
 * `referrer` is rendered origin-only and control-stripped by the command layer
 * (V-8); the record carries the stored `referrer_bounded` value verbatim.
 */
struct RelatedEvent
{
    ///< Event time, UTC epoch seconds.
    long long occurred_at = 0;

    ///< The slug the event was recorded against.
    std::string slug;

    ///< Coarse risk level of the event.
    std::string risk_level = "low";

    ///< The stored bounded referrer (origin-only / control-stripped on output).
    std::string referrer;
};

/**
 * @brief Which relation a `visitor.related` read traverses (ADR 0004 §6; each
 * relation is a fixed literal route sub-path, never a captured variable).
 */
enum class VisitorRelation
{
    ///< Recent `tracking_event` rows for the visitor.
    events,

    ///< `fingerprint` rows for the visitor.
    fingerprints,

    ///< `ip_address` rows the visitor was seen from.
    ips
};

/**
 * @brief One page of `visitor.related` rows: exactly one of the typed vectors
 * is filled (per the requested @ref VisitorRelation), plus the pre-paging
 * total.
 */
struct VisitorRelatedPage
{
    ///< Filled when the relation is @ref VisitorRelation::fingerprints.
    std::vector<RelatedFingerprint> fingerprints;

    ///< Filled when the relation is @ref VisitorRelation::ips.
    std::vector<RelatedIp> ips;

    ///< Filled when the relation is @ref VisitorRelation::events.
    std::vector<RelatedEvent> events;

    ///< Total matching related rows before paging.
    std::uint64_t total = 0;
};

/**
 * @brief A set of counter increments applied atomically to one visitor-profile
 * row by @ref IVisitorProfileRepository::BumpCounters (Task 06.0's tracking
 * pipeline write path).
 *
 * Each field is a **non-negative delta added** to the corresponding stored
 * counter (`new = old + delta`), never an absolute value — so concurrent
 * tracking writes accumulate instead of clobbering. @ref last_seen_at is the
 * one non-counter field: when positive it advances the row's `last_seen_at` to
 * `max(stored, last_seen_at)` (a newer sighting), and is ignored when `0`. The
 * risk score/level are **never** touched here: they are derived server-side by
 * Task 06.0's `SuspicionAnalyzer` (via @ref IVisitorProfileRepository::Upsert)
 * and are not settable through any counter-bump or command argument (T-180).
 */
struct VisitorCounterDelta
{
    ///< Amount added to `redirect_count`.
    std::uint64_t redirect_count = 0;

    ///< Amount added to `known_fingerprint_count`.
    std::uint64_t known_fingerprint_count = 0;

    ///< Amount added to `known_ip_count`.
    std::uint64_t known_ip_count = 0;

    ///< Amount added to `regeneration_attempt_count`.
    std::uint64_t regeneration_attempt_count = 0;

    ///< When positive, advances the row's `last_seen_at` to the later of the
    ///< stored value and this (UTC epoch seconds); `0` leaves `last_seen_at`
    ///< unchanged. Never moves `last_seen_at` backwards.
    long long last_seen_at = 0;
};

/**
 * @brief Storage port for the `visitor.*` read surface and Task 06.0's write
 * path (ADR 0004 §6/§12).
 *
 * Reached only through the typed, masked `visitor.*` commands — never through
 * the generic `db.rows` browser (the identity tables are in `k_forbidden_names`
 * and no identity `ITableSource` is registered). Hash-only: no method returns a
 * `*_hash` value or a raw IP. Expected failures use the `bool` + `*error`
 * convention and never throw; an empty/pre-06.0 database is a zero-state
 * success. Two adapters implement it (in-memory, SQL) and pass the shared
 * contract suite.
 */
class IVisitorProfileRepository
{
public:
    /**
     * @brief Virtual destructor; implementations may be destroyed through a
     * base pointer.
     */
    virtual ~IVisitorProfileRepository() = default;

    /**
     * @brief Lists visitor-profile summaries for @p query (paged, sorted,
     * exact-match filtered).
     * @param query The validated list query (paging + fixed sort + optional
     * exact `risk_level`).
     * @param[out] out Receives the page on success; cleared then filled. Must
     * be non-null; left unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason; left untouched on success.
     * @return `true` on success (including an empty zero-state); `false` only
     * on a backend failure or when @p out is null.
     */
    virtual bool List(const VisitorListQuery& query,
                      VisitorListPage* out,
                      std::string* error) = 0;

    /**
     * @brief Reads one visitor profile by its surrogate @p id.
     * @param id The opaque surrogate id (already grammar-validated by the
     * caller).
     * @param[out] out Receives the record when found; must be non-null. Left
     * unmodified when not found or on failure.
     * @param[out] found Receives `true` when a row exists, `false` when not;
     * must be non-null. Only meaningful when the call returns `true`.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on a successful read (whether or not a row was found);
     * `false` only on a backend failure or a null @p out / @p found.
     */
    virtual bool GetById(const std::string& id,
                         VisitorProfileRecord* out,
                         bool* found,
                         std::string* error) = 0;

    /**
     * @brief Lists the rows related to visitor @p id by @p relation (paged).
     * @param id The visitor's surrogate id.
     * @param relation Which relation to traverse (events/fingerprints/ips).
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
                             VisitorRelation relation,
                             std::size_t offset,
                             std::size_t limit,
                             VisitorRelatedPage* out,
                             std::string* error) = 0;

    /**
     * @brief Inserts or replaces a visitor-profile row (Task 06.0's writer).
     *
     * Present so the schema owner (Task 05.0) pins the write contract the
     * tracking pipeline will call; the `visitor.*` read commands never invoke
     * it. The record's surrogate @ref VisitorProfileRecord::id must be a valid
     * identity id (minted via `storage::generateIdentityId`).
     * @param record The row to upsert.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure or an invalid id.
     */
    virtual bool Upsert(const VisitorProfileRecord& record,
                        std::string* error) = 0;

    /**
     * @brief Atomically adds the deltas in @p delta to one visitor row's
     * counters (Task 06.0's tracking pipeline write path; the `visitor.*` read
     * commands never invoke it).
     *
     * The counters are incremented in a single bound SQL `UPDATE` (`col = col +
     * :delta`), so concurrent tracking writes accumulate rather than clobber
     * (never a read-modify-write race). A positive @ref
     * VisitorCounterDelta::last_seen_at advances `last_seen_at` to the later of
     * the stored value and the delta; the risk score/level are never written
     * here (T-180). A delta of all-zero is a well-formed no-op that still
     * reports whether the row exists.
     * @param id The target visitor's surrogate id (already grammar-validated by
     * the caller). An empty id is rejected.
     * @param delta The counter increments and optional `last_seen_at` advance.
     * @param[out] found Receives `true` when the row existed and was updated,
     * `false` when no row has @p id (then nothing was written); must be
     * non-null. Only meaningful when the call returns `true`.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason; left untouched on success.
     * @return `true` on a successful bump attempt (whether or not a row
     * matched); `false` only on a backend failure, an empty @p id, or a null @p
     * found.
     */
    virtual bool BumpCounters(const std::string& id,
                              const VisitorCounterDelta& delta,
                              bool* found,
                              std::string* error) = 0;
};

}  // namespace storage
}  // namespace url_shortener
