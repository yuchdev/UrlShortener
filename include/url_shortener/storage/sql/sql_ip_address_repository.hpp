#pragma once

#include <mutex>
#include <string>

#include <soci/soci.h>

#include "url_shortener/storage/i_ip_address_repository.hpp"

namespace url_shortener
{
namespace storage
{
namespace sql
{

/**
 * @brief SQL @ref IIpAddressRepository over the `007_admin_identity` tables
 * (ADR 0004 §12, Task 05.0 subtask 02).
 *
 * Opens its own SOCI session to the identity store and serializes every
 * operation through an internal mutex, exactly like
 * `SqlVisitorProfileRepository`. It does **not** bootstrap the schema. All
 * predicates are bound; the `ORDER BY` column/direction come from the validated
 * sort enum (T-170). Read queries
 * **never** SELECT the `ip_hash` column, and no query ever stores or returns a
 * full IP — only the coarse `ip_coarse` network and the surrogate id (T-168/
 * T-169). Thread-safety: the owned session is used only under @ref mutex_.
 */
class SqlIpAddressRepository final : public IIpAddressRepository
{
public:
    /**
     * @brief Opens the identity-store session for @p dsn (no schema bootstrap).
     * @param dsn The storage DSN (SQLite path or PostgreSQL connection string);
     * never logged. On SQLite a `busy_timeout` is set.
     * @param busy_timeout_ms SQLite `PRAGMA busy_timeout` in milliseconds
     * (default `5000`); Task 06.0's tracking writer passes the short `250`
     * (D5 / T-207). Ignored on PostgreSQL.
     * @throws soci::soci_error when the session cannot be opened.
     */
    explicit SqlIpAddressRepository(const std::string& dsn,
                                    int busy_timeout_ms = 5000);

    /// @copydoc IIpAddressRepository::List
    bool List(const IpListQuery& query,
              IpListPage* out,
              std::string* error) override;

    /// @copydoc IIpAddressRepository::GetById
    bool GetById(const std::string& id,
                 IpRecord* out,
                 bool* found,
                 std::string* error) override;

    /// @copydoc IIpAddressRepository::ListRelated
    bool ListRelated(const std::string& id,
                     IpRelation relation,
                     std::size_t offset,
                     std::size_t limit,
                     IpRelatedPage* out,
                     std::string* error) override;

    /// @copydoc IIpAddressRepository::Upsert
    bool Upsert(const IpRecord& record, std::string* error) override;

    /// @copydoc IIpAddressRepository::GetByIpHash
    bool GetByIpHash(const std::string& ip_hash,
                     IpRecord* out,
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
