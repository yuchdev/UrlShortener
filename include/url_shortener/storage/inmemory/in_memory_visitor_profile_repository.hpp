#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "url_shortener/storage/i_visitor_profile_repository.hpp"

namespace url_shortener
{
namespace storage
{

/**
 * @brief In-memory @ref IVisitorProfileRepository for unit/service tests and
 * the default admin runtime zero-state (ADR 0004 §12, Task 05.0).
 *
 * `Upsert` maintains the summary rows; the related fingerprint/ip/event rows
 * are
 * **fixture-settable** (via @ref setRelatedFingerprints / @ref setRelatedIps /
 * @ref setRelatedEvents) so a service test can feed the exact related shapes
 * the SQL join will one day produce without standing up a database. Every
 * method is guarded by a mutex, so the adapter is safe to share across the
 * admin thread and a test thread.
 */
class InMemoryVisitorProfileRepository final : public IVisitorProfileRepository
{
public:
    /**
     * @brief Seeds/overwrites the full set of visitor-profile summary rows.
     * @param rows The rows to hold (copied).
     */
    void setProfiles(std::vector<VisitorProfileRecord> rows);

    /**
     * @brief Seeds the related fingerprints for one visitor id.
     * @param visitor_id The visitor surrogate id.
     * @param rows The related fingerprint rows (copied).
     */
    void setRelatedFingerprints(const std::string& visitor_id,
                                std::vector<RelatedFingerprint> rows);

    /**
     * @brief Seeds the related IPs for one visitor id.
     * @param visitor_id The visitor surrogate id.
     * @param rows The related IP rows (copied).
     */
    void setRelatedIps(const std::string& visitor_id,
                       std::vector<RelatedIp> rows);

    /**
     * @brief Seeds the related events for one visitor id.
     * @param visitor_id The visitor surrogate id.
     * @param rows The related event rows (copied).
     */
    void setRelatedEvents(const std::string& visitor_id,
                          std::vector<RelatedEvent> rows);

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
    ///< Guards every member below.
    std::mutex m_mutex_;

    ///< The visitor-profile summary rows, keyed by surrogate id (insertion into
    ///< a vector is unnecessary; sort/paging happen on read).
    std::vector<VisitorProfileRecord> m_profiles_;

    ///< Fixture-seeded related fingerprints per visitor id.
    std::map<std::string, std::vector<RelatedFingerprint>> m_fingerprints_;

    ///< Fixture-seeded related IPs per visitor id.
    std::map<std::string, std::vector<RelatedIp>> m_ips_;

    ///< Fixture-seeded related events per visitor id.
    std::map<std::string, std::vector<RelatedEvent>> m_events_;
};

}  // namespace storage
}  // namespace url_shortener
