#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "url_shortener/storage/i_ip_address_repository.hpp"

namespace url_shortener
{
namespace storage
{

/**
 * @brief In-memory @ref IIpAddressRepository for unit/contract tests and the
 * default admin runtime zero-state (ADR 0004 §12, Task 05.0 subtask 02).
 *
 * `Upsert` maintains the coarse summary rows; the related event/fingerprint/
 * visitor rows are **fixture-settable** so a service test can feed the exact
 * related shapes the SQL join will produce without a database. Every method is
 * mutex-guarded. Reads never surface `ip_hash` (it is write-path only).
 */
class InMemoryIpAddressRepository final : public IIpAddressRepository
{
public:
    /**
     * @brief Seeds/overwrites the full set of IP summary rows.
     * @param rows The rows to hold (copied).
     */
    void setIps(std::vector<IpRecord> rows);

    /**
     * @brief Seeds the related events for one IP id.
     * @param ip_id The IP surrogate id.
     * @param rows The related event rows (copied).
     */
    void setRelatedEvents(const std::string& ip_id,
                          std::vector<RelatedEvent> rows);

    /**
     * @brief Seeds the related fingerprints for one IP id.
     * @param ip_id The IP surrogate id.
     * @param rows The related fingerprint rows (copied).
     */
    void setRelatedFingerprints(const std::string& ip_id,
                                std::vector<RelatedFingerprint> rows);

    /**
     * @brief Seeds the related visitors for one IP id.
     * @param ip_id The IP surrogate id.
     * @param rows The related visitor rows (copied).
     */
    void setRelatedVisitors(const std::string& ip_id,
                            std::vector<RelatedVisitor> rows);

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
    ///< Guards every member below.
    std::mutex m_mutex_;

    ///< The IP summary rows.
    std::vector<IpRecord> m_ips_;

    ///< Related events per IP id.
    std::map<std::string, std::vector<RelatedEvent>> m_events_;

    ///< Related fingerprints per IP id.
    std::map<std::string, std::vector<RelatedFingerprint>> m_fingerprints_;

    ///< Related visitors per IP id.
    std::map<std::string, std::vector<RelatedVisitor>> m_visitors_;
};

}  // namespace storage
}  // namespace url_shortener
