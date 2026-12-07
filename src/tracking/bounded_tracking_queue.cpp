#include "url_shortener/tracking/bounded_tracking_queue.hpp"

#include <stdexcept>
#include <utility>

namespace url_shortener
{
namespace tracking
{

BoundedTrackingQueue::BoundedTrackingQueue(std::size_t capacity)
    : m_capacity_(capacity)
{
    if (capacity == 0) {
        throw std::invalid_argument(
            "BoundedTrackingQueue capacity must be > 0");
    }
}

EnqueueResult BoundedTrackingQueue::try_enqueue(TrackingIngestItem item) noexcept
{
    try {
        std::unique_lock<std::mutex> lock(m_mutex_);
        if (m_queue_.size() >= m_capacity_) {
            ++m_dropped_total_;
            return EnqueueResult::dropped_full;
        }
        m_queue_.push_back(std::move(item));
        ++m_enqueued_total_;
        lock.unlock();
        m_cv_.notify_one();
        return EnqueueResult::enqueued;
    }
    catch (...) {
        // Honour noexcept: a move/allocation failure is a drop, like the
        // analytics queue. Counter bump may be skipped if the lock itself
        // threw; that is acceptable for a best-effort drop path.
        return EnqueueResult::dropped_full;
    }
}

bool BoundedTrackingQueue::try_dequeue(TrackingIngestItem& out) noexcept
{
    try {
        std::scoped_lock lock(m_mutex_);
        if (m_queue_.empty()) {
            return false;
        }
        out = std::move(m_queue_.front());
        m_queue_.pop_front();
        return true;
    }
    catch (...) {
        return false;
    }
}

bool BoundedTrackingQueue::wait_dequeue(
    TrackingIngestItem& out, std::chrono::milliseconds timeout) noexcept
{
    try {
        std::unique_lock<std::mutex> lock(m_mutex_);
        const bool ready = m_cv_.wait_for(
            lock, timeout, [this] { return !m_queue_.empty() || m_stop_; });
        if (!ready || m_queue_.empty()) {
            return false;
        }
        out = std::move(m_queue_.front());
        m_queue_.pop_front();
        return true;
    }
    catch (...) {
        return false;
    }
}

void BoundedTrackingQueue::notify_stop() noexcept
{
    {
        std::scoped_lock lock(m_mutex_);
        m_stop_ = true;
    }
    m_cv_.notify_all();
}

QueueStats BoundedTrackingQueue::get_stats() const noexcept
{
    std::scoped_lock lock(m_mutex_);
    QueueStats stats;
    stats.depth = m_queue_.size();
    stats.enqueued_total = m_enqueued_total_;
    stats.dropped_total = m_dropped_total_;
    return stats;
}

}  // namespace tracking
}  // namespace url_shortener
