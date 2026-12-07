#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "url_shortener/storage/i_tracking_event_repository.hpp"

namespace url_shortener
{
namespace storage
{

/**
 * @brief In-memory @ref ITrackingEventRepository for unit/contract tests and the
 * default admin runtime (ADR 0004 §12, Task 05.0).
 *
 * `Insert` appends a row; `HasAny`/`PerSlugCounts` compute over the held rows so
 * a test can insert events and observe `tracking.available` flip to `true` and
 * the per-slug distinct counts become real — exactly as the SQL adapter does over
 * `tracking_event`. Mutex-guarded for concurrent use.
 *
 * "Suspicious" is any event whose `risk_level` is not `low` (ADR 0004 §12 /
 * Task 06.0's classification), counted exactly (no small-cohort suppression —
 * owner ruling).
 */
class InMemoryTrackingEventRepository final : public ITrackingEventRepository
{
public:
    /// @copydoc ITrackingEventRepository::Insert
    bool Insert(const TrackingEventRecord& record, std::string* error) override;

    /// @copydoc ITrackingEventRepository::HasAny
    bool HasAny(bool* out, std::string* error) override;

    /// @copydoc ITrackingEventRepository::PerSlugCounts
    bool PerSlugCounts(const AnalyticsRange& range,
                       const std::vector<std::string>& slugs,
                       std::map<std::string, SlugIdentityCounts>* out,
                       std::string* error) override;

    /// @copydoc ITrackingEventRepository::HasVisitorFingerprintEvent
    bool HasVisitorFingerprintEvent(const std::string& visitor_profile_id,
                                    const std::string& fingerprint_id,
                                    bool* out,
                                    std::string* error) override;

    /// @copydoc ITrackingEventRepository::HasVisitorIpEvent
    bool HasVisitorIpEvent(const std::string& visitor_profile_id,
                           const std::string& ip_id,
                           bool* out,
                           std::string* error) override;

    /**
     * @brief Number of stored events (test observability).
     * @return The current row count.
     */
    std::size_t size() const;

    /**
     * @brief Snapshot copy of the stored events (test observability).
     *
     * Lets Task 06.0's worker/contract tests assert the exact fields the
     * explorer related-lists read (slug, occurred_at, risk_level, origin-only
     * `referrer_bounded`, and the visitor/fingerprint/ip surrogate links).
     * @return A copy of the stored rows.
     */
    std::vector<TrackingEventRecord> events() const;

private:
    ///< Guards @ref m_events_.
    mutable std::mutex m_mutex_;

    ///< The stored tracking events.
    std::vector<TrackingEventRecord> m_events_;
};

}  // namespace storage
}  // namespace url_shortener
