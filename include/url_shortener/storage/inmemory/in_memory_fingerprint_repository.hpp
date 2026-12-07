#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "url_shortener/storage/i_fingerprint_repository.hpp"

namespace url_shortener
{
namespace storage
{

/**
 * @brief In-memory @ref IFingerprintRepository for unit/contract tests and the
 * default admin runtime zero-state (ADR 0004 §12, Task 05.0 subtask 02).
 *
 * `Upsert` maintains the summary rows and `AppendSignal`/`RecordRegeneration`
 * accumulate the write-path rows; the related event/ip rows are
 * **fixture-settable** (via @ref setRelatedEvents / @ref setRelatedIps) so a
 * service test can feed the exact related shapes the SQL join will produce
 * without a database. Every method is mutex-guarded, so the adapter is safe to
 * share across the admin thread and a test thread. Reads never surface a
 * `*_hash` (the hash columns are write-path only).
 */
class InMemoryFingerprintRepository final : public IFingerprintRepository
{
public:
    /**
     * @brief Seeds/overwrites the full set of fingerprint summary rows.
     * @param rows The rows to hold (copied).
     */
    void setFingerprints(std::vector<FingerprintRecord> rows);

    /**
     * @brief Seeds the recorded signals for one fingerprint id.
     * @param fingerprint_id The fingerprint surrogate id.
     * @param rows The signal rows (copied).
     */
    void setSignals(const std::string& fingerprint_id,
                    std::vector<FingerprintSignal> rows);

    /**
     * @brief Seeds the related events for one fingerprint id.
     * @param fingerprint_id The fingerprint surrogate id.
     * @param rows The related event rows (copied).
     */
    void setRelatedEvents(const std::string& fingerprint_id,
                          std::vector<RelatedEvent> rows);

    /**
     * @brief Seeds the related IPs for one fingerprint id.
     * @param fingerprint_id The fingerprint surrogate id.
     * @param rows The related IP rows (copied).
     */
    void setRelatedIps(const std::string& fingerprint_id,
                       std::vector<RelatedIp> rows);

    /**
     * @brief Seeds the related regeneration events for one fingerprint id.
     * @param fingerprint_id The fingerprint surrogate id.
     * @param rows The regeneration rows (copied).
     */
    void setRelatedRegenerations(const std::string& fingerprint_id,
                                 std::vector<RelatedRegeneration> rows);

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
    ///< Guards every member below.
    std::mutex m_mutex_;

    ///< The fingerprint summary rows.
    std::vector<FingerprintRecord> m_fingerprints_;

    ///< Recorded signals per fingerprint id.
    std::map<std::string, std::vector<FingerprintSignal>> m_signals_;

    ///< Related events per fingerprint id.
    std::map<std::string, std::vector<RelatedEvent>> m_events_;

    ///< Related IPs per fingerprint id.
    std::map<std::string, std::vector<RelatedIp>> m_ips_;

    ///< Related regeneration events per fingerprint id.
    std::map<std::string, std::vector<RelatedRegeneration>> m_regenerations_;
};

}  // namespace storage
}  // namespace url_shortener
