#pragma once

#include <mutex>
#include <string>

#include <soci/soci.h>

#include "url_shortener/storage/i_fingerprint_repository.hpp"

namespace url_shortener
{
namespace storage
{
namespace sql
{

/**
 * @brief SQL @ref IFingerprintRepository over the `007_admin_identity` tables
 * (ADR 0004 §12, Task 05.0 subtask 02).
 *
 * Opens its own SOCI session to the identity store (a second/Nth connection to
 * the admin SQLite file, or the PostgreSQL connection) and serializes every
 * operation through an internal mutex, exactly like
 * `SqlVisitorProfileRepository`. It does **not** bootstrap the schema — the
 * single owner
 * (`SqlIdentitySchema::Bootstrap`) must have created the tables before this
 * adapter serves traffic.
 *
 * All predicates are bound parameters; the `ORDER BY` column/direction come
 * from the validated sort enum (never client text; T-170). Read queries
 * **never** SELECT the `fingerprint_hash`/`visitor_id_hash` columns, so a view
 * can never surface a hash (T-168). Thread-safety: the owned session is used
 * only under
 * @ref mutex_.
 */
class SqlFingerprintRepository final : public IFingerprintRepository
{
public:
    /**
     * @brief Opens the identity-store session for @p dsn (no schema bootstrap).
     * @param dsn The storage DSN (SQLite path or PostgreSQL connection string);
     * never logged. On SQLite a `busy_timeout` is set.
     * @param busy_timeout_ms SQLite `PRAGMA busy_timeout` in milliseconds for
     * the owned connection (default `5000`). Task 06.0's tracking writer passes
     * the short `250` so it yields the single-writer lock quickly and drops
     * under contention rather than starving admin login/audit writes (D5 /
     * T-207). Ignored on PostgreSQL.
     * @throws soci::soci_error when the session cannot be opened.
     */
    explicit SqlFingerprintRepository(const std::string& dsn,
                                      int busy_timeout_ms = 5000);

    /// @copydoc IFingerprintRepository::List
    bool List(const FingerprintListQuery& query,
              FingerprintListPage* out,
              std::string* error) override;

    /// @copydoc IFingerprintRepository::GetById
    bool GetById(const std::string& id,
                 FingerprintRecord* out,
                 bool* found,
                 std::string* error) override;

    /// @copydoc IFingerprintRepository::ListSignals
    bool ListSignals(const std::string& id,
                     std::vector<FingerprintSignal>* out,
                     std::string* error) override;

    /// @copydoc IFingerprintRepository::ListRelated
    bool ListRelated(const std::string& id,
                     FingerprintRelation relation,
                     std::size_t offset,
                     std::size_t limit,
                     FingerprintRelatedPage* out,
                     std::string* error) override;

    /// @copydoc IFingerprintRepository::Upsert
    bool Upsert(const FingerprintRecord& record, std::string* error) override;

    /// @copydoc IFingerprintRepository::AppendSignal
    bool AppendSignal(const std::string& fingerprint_id,
                      const FingerprintSignal& signal,
                      long long created_at,
                      std::string* error) override;

    /// @copydoc IFingerprintRepository::RecordRegeneration
    bool RecordRegeneration(const std::string& visitor_profile_id,
                            const std::string& fingerprint_id,
                            long long occurred_at,
                            std::string* error) override;

    /// @copydoc IFingerprintRepository::GetByFingerprintHash
    bool GetByFingerprintHash(const std::string& fingerprint_hash,
                              FingerprintRecord* out,
                              bool* found,
                              std::string* error) override;

    /// @copydoc IFingerprintRepository::FindVisitorIdByVisitorHash
    bool FindVisitorIdByVisitorHash(const std::string& visitor_id_hash,
                                    std::string* out_visitor_id,
                                    bool* found,
                                    std::string* error) override;

private:
    ///< `true` when @ref session_ addresses PostgreSQL; `false` for SQLite.
    bool is_postgres_ = false;

    ///< Serializes every operation on the owned session.
    std::mutex mutex_;

    ///< The owned identity-store session.
    soci::session session_;
};

}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
