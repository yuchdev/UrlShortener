#pragma once

#include <mutex>
#include <string>

#include <soci/soci.h>

#include "url_shortener/storage/i_visitor_profile_repository.hpp"

namespace url_shortener
{
namespace storage
{
namespace sql
{

/**
 * @brief SQL @ref IVisitorProfileRepository over the `007_admin_identity`
 * tables (ADR 0004 §12, Task 05.0).
 *
 * Opens its own SOCI session to the identity store (a second/Nth connection to
 * the admin SQLite file, or the PostgreSQL connection) and serializes every
 * operation through an internal mutex, exactly like `SqlAdminAuditRepository`.
 * It does **not** bootstrap the schema — the single owner
 * (`SqlIdentitySchema::Bootstrap`) must have created the tables before this
 * adapter serves traffic (the admin composition guarantees this).
 *
 * All predicates are bound parameters; the `ORDER BY` column and direction are
 * chosen from a fixed literal set by the validated sort enum (never from client
 * text), satisfying T-170. Reads return only surrogate ids and coarse display
 * fields — never a `*_hash` (T-168).
 *
 * Thread-safety: the owned session is used only under @ref mutex_, so
 * concurrent calls are serialized and safe.
 */
class SqlVisitorProfileRepository final : public IVisitorProfileRepository
{
public:
    /**
     * @brief Opens the identity-store session for @p dsn (no schema bootstrap).
     * @param dsn The storage DSN (SQLite path or PostgreSQL connection string);
     * never logged. On SQLite a `busy_timeout` is set so a transient
     * cross-connection writer lock waits rather than failing.
     * @throws soci::soci_error when the session cannot be opened.
     */
    explicit SqlVisitorProfileRepository(const std::string& dsn,
                                         int busy_timeout_ms = 5000);

    /// @copydoc IVisitorProfileRepository::List
    bool List(const VisitorListQuery& query,
              VisitorListPage* out,
              std::string* error) override;

    /// @copydoc IVisitorProfileRepository::GetById
    bool GetById(const std::string& id,
                 VisitorProfileRecord* out,
                 bool* found,
                 std::string* error) override;

    /// @copydoc IVisitorProfileRepository::ListRelated
    bool ListRelated(const std::string& id,
                     VisitorRelation relation,
                     std::size_t offset,
                     std::size_t limit,
                     VisitorRelatedPage* out,
                     std::string* error) override;

    /// @copydoc IVisitorProfileRepository::Upsert
    bool Upsert(const VisitorProfileRecord& record,
                std::string* error) override;

    /// @copydoc IVisitorProfileRepository::BumpCounters
    bool BumpCounters(const std::string& id,
                      const VisitorCounterDelta& delta,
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
