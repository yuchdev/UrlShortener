#include "url_shortener/tracking/tracking_ingest_service.hpp"

#include <atomic>
#include <utility>

namespace url_shortener
{
namespace tracking
{

namespace
{

///< Process-wide tracking ingest front end the public router reads. Published
///< with release ordering by the composition root before serving; read with
///< acquire ordering by the router build. `nullptr` means tracking is off.
std::atomic<TrackingIngestService*> g_tracking_service {nullptr};

}  // namespace

TrackingIngestService::TrackingIngestService(BoundedTrackingQueue& queue)
    : m_queue_(queue)
{
}

bool TrackingIngestService::enqueue(TrackingIngestItem item)
{
    const EnqueueResult result = m_queue_.try_enqueue(std::move(item));
    if (result == EnqueueResult::enqueued) {
        m_metrics_.accepted.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    m_metrics_.dropped_overflow.fetch_add(1, std::memory_order_relaxed);
    return false;
}

TrackingIngestMetrics& TrackingIngestService::metrics() noexcept
{
    return m_metrics_;
}

const TrackingIngestMetrics& TrackingIngestService::metrics() const noexcept
{
    return m_metrics_;
}

void set_global_tracking_ingest_service(TrackingIngestService* service) noexcept
{
    g_tracking_service.store(service, std::memory_order_release);
}

TrackingIngestService* global_tracking_ingest_service() noexcept
{
    return g_tracking_service.load(std::memory_order_acquire);
}

}  // namespace tracking
}  // namespace url_shortener
