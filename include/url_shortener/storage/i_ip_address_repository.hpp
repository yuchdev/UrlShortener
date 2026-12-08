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
 * @brief One stored IP-address summary row (ADR 0004 §12, Task 05.0 subtask
 * 02).
 *
 * Coarse-only: the row stores the coarse display network @ref ip_coarse (IPv4
 * `/24`, IPv6 `/48`) — **no full IP is ever stored** — plus the surrogate
 * @ref id. The HMAC join key @ref ip_hash is carried here only for Task 06.0's
 * `Upsert` write path, is **not** populated by the read methods, and never
 * enters a view (T-168/T-169). Every role receives the same coarse output;
 * there is no `ips:read_full` branch (ADR 0004 §5). `current_risk_*` /
 * `redirect_count` are written only by Task 06.0 and read `0`/`low` until then
 * (T-180).
 */
struct IpRecord
{
    ///< Opaque surrogate id (lowercase 32-hex; @ref isValidIdentityId). The
    ///< only IP identifier a response emits.
    std::string id;

    ///< Coarse display network (IPv4 `/24`, IPv6 `/48`); never a full IP.
    std::string ip_coarse;

    ///< First time this coarse network was seen, UTC epoch seconds.
    long long first_seen_at = 0;

    ///< Most recent time this coarse network was seen, UTC epoch seconds.
    long long last_seen_at = 0;

    ///< Redirects attributed to this coarse network.
    std::uint64_t redirect_count = 0;

    ///< Current coarse risk score (`0..100`), written by Task 06.0.
    std::uint32_t current_risk_score = 0;

    ///< Current coarse risk level (`low`/`medium`/`high`/`critical`); `low`
    ///< until Task 06.0 populates it.
    std::string current_risk_level = "low";

    ///< **Write-path only (Task 06.0's `Upsert`).** The HMAC over the COARSE
    ///< value (so a salt leak reveals at most the `/24`/`/48`, never the host);
    ///< a server-side unique join key that never enters a view and is never
    ///< read back (T-168/T-169).
    std::string ip_hash;
};

/**
 * @brief The `sort_by` fields the `ip.list` allowlist accepts (ADR 0004 §6; the
 * command validates the wire token against this set).
 */
enum class IpSortBy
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
 * @brief A validated `ip.list` query: paging, a fixed sort, and an exact-match
 * enumerated `risk_level` filter only (ADR 0004 §6; threat model T-170).
 *
 * There is **no** free-text `q` and no `LIKE`/prefix on any column (in
 * particular never on `ip_hash`). All predicates are bound parameters.
 */
struct IpListQuery
{
    ///< Rows to skip (offset paging; the command caps the page at 500).
    std::size_t offset = 0;

    ///< Maximum rows to return (1..500; the command clamps it).
    std::size_t limit = 50;

    ///< Sort field (default `last_seen_at`).
    IpSortBy sort_by = IpSortBy::last_seen_at;

    ///< `true` for descending order (the default), `false` for ascending.
    bool descending = true;

    ///< Optional exact-match `current_risk_level` filter; empty means no
    ///< filter.
    std::string risk_level;
};

/**
 * @brief One page of IP-address summaries plus the pre-paging total.
 */
struct IpListPage
{
    ///< The requested window of IP rows.
    std::vector<IpRecord> items;

    ///< Total matching rows before paging.
    std::uint64_t total = 0;
};

/**
 * @brief A related visitor summary for `ip.related{relation=visitors}`.
 *
 * Carries only the surrogate @ref id and coarse display fields — never a hash.
 */
struct RelatedVisitor
{
    ///< Opaque surrogate visitor id.
    std::string id;

    ///< Most recent time this visitor was seen, UTC epoch seconds.
    long long last_seen_at = 0;

    ///< Redirects attributed to this visitor.
    std::uint64_t redirect_count = 0;

    ///< Coarse risk level of the visitor.
    std::string current_risk_level = "low";
};

/**
 * @brief Which relation an `ip.related` read traverses (ADR 0004 §6; each
 * relation is a fixed literal route sub-path, never a captured variable).
 */
enum class IpRelation
{
    ///< Recent `tracking_event` rows for the IP.
    events,

    ///< `fingerprint` rows seen from the IP.
    fingerprints,

    ///< `visitor_profile` rows seen from the IP.
    visitors
};

/**
 * @brief One page of `ip.related` rows: exactly one of the typed vectors is
 * filled (per the requested @ref IpRelation), plus the pre-paging total.
 */
struct IpRelatedPage
{
    ///< Filled when the relation is @ref IpRelation::events.
    std::vector<RelatedEvent> events;

    ///< Filled when the relation is @ref IpRelation::fingerprints.
    std::vector<RelatedFingerprint> fingerprints;

    ///< Filled when the relation is @ref IpRelation::visitors.
    std::vector<RelatedVisitor> visitors;

    ///< Total matching related rows before paging.
    std::uint64_t total = 0;
};

/**
 * @brief Storage port for the `ip.*` read surface and Task 06.0's write path
 * (ADR 0004 §6/§12, Task 05.0 subtask 02).
 *
 * Reached only through the typed, masked `ip.*` commands (Admin-only). Every
 * role gets the same coarse `ip_coarse` + surrogate `id`; no full IP and no
 * `ip_hash` is ever returned (T-168/T-169). Expected failures use the `bool` +
 * `*error` convention and never throw; an empty/pre-06.0 database is a
 * zero-state success. Two adapters implement it (in-memory, SQL) and pass the
 * shared contract suite. The SQL adapter binds every value and uses
 * fixed-literal `ORDER BY`/`GROUP BY` (T-170/T-172).
 */
class IIpAddressRepository
{
public:
    /**
     * @brief Virtual destructor; implementations may be destroyed through a
     * base pointer.
     */
    virtual ~IIpAddressRepository() = default;

    /**
     * @brief Lists IP summaries for @p query (paged, sorted, exact-match
     * filtered).
     * @param query The validated list query (paging + fixed sort + optional
     * exact `risk_level`).
     * @param[out] out Receives the page on success; cleared then filled. Must
     * be non-null; left unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success (including an empty zero-state); `false` only
     * on a backend failure or when @p out is null.
     */
    virtual bool List(const IpListQuery& query,
                      IpListPage* out,
                      std::string* error) = 0;

    /**
     * @brief Reads one IP by its surrogate @p id (the `ip_hash` column is never
     * read into @p out).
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
                         IpRecord* out,
                         bool* found,
                         std::string* error) = 0;

    /**
     * @brief Lists the rows related to IP @p id by @p relation (paged).
     * @param id The IP's surrogate id.
     * @param relation Which relation to traverse
     * (events/fingerprints/visitors).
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
                             IpRelation relation,
                             std::size_t offset,
                             std::size_t limit,
                             IpRelatedPage* out,
                             std::string* error) = 0;

    /**
     * @brief Inserts or replaces an IP row (Task 06.0's writer).
     *
     * Present so the schema owner (Task 05.0) pins the write contract; the
     * `ip.*` read commands never invoke it. The record's surrogate
     * @ref IpRecord::id must be a valid identity id, and its @ref
     * IpRecord::ip_hash (the HMAC of the COARSE value) is the unique
     * server-side join key.
     * @param record The row to upsert (including the server-side `ip_hash`).
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on success; `false` on a backend failure or an invalid id.
     */
    virtual bool Upsert(const IpRecord& record, std::string* error) = 0;

    /**
     * @brief Resolves an existing IP row by its unique server-side HMAC join
     * key over the **coarse** value (Task 06.0's writer; not a read-command
     * surface).
     *
     * Lets the tracking worker reconcile the stable surrogate id (and pre-event
     * counters) for a coarse network it has already hashed, so repeat sightings
     * of the same `/24`/`/48` accumulate on one row. Unlike the `ip_hash`-
     * stripping read methods, @p out may carry the server-side join key because
     * this is the write path.
     * @param ip_hash The HMAC of the coarse value; empty is rejected.
     * @param[out] out Receives the full row (surrogate id, coarse network,
     * counters) when found; must be non-null. Left unmodified when not found.
     * @param[out] found Receives `true` when a row exists, `false` when not;
     * must be non-null. Only meaningful when the call returns `true`.
     * @param[out] error If non-null and the call fails, receives a backend
     * reason.
     * @return `true` on a successful lookup (found or not); `false` only on a
     * backend failure, an empty @p ip_hash, or a null @p out / @p found.
     */
    virtual bool GetByIpHash(const std::string& ip_hash,
                             IpRecord* out,
                             bool* found,
                             std::string* error) = 0;
};

}  // namespace storage
}  // namespace url_shortener
