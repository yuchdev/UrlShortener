#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>

#include "url_shortener/tracking/tracking_item.hpp"

namespace url_shortener
{
namespace tracking
{

/**
 * @brief Outcome of a non-blocking enqueue attempt on a
 * @ref BoundedTrackingQueue (mirrors `analytics::EnqueueResult`).
 */
enum class EnqueueResult
{
    ///< The item was buffered and will be drained by the worker.
    enqueued,

    ///< The item was discarded: the queue was at capacity, or moving the item
    ///< into the deque threw (swallowed to honour `noexcept`). The caller is
    ///< not told which — both are reported identically (drop-on-overflow,
    ///< best-effort; T-209).
    dropped_full
};

/** @brief Point-in-time snapshot of a @ref BoundedTrackingQueue. */
struct QueueStats
{
    ///< Items currently buffered; point-in-time, may be stale immediately.
    std::size_t depth = 0;

    ///< Lifetime count of items successfully enqueued; monotonic.
    std::uint64_t enqueued_total = 0;

    ///< Lifetime count of items dropped on overflow; monotonic.
    std::uint64_t dropped_total = 0;
};

/**
 * @brief Bounded, mutex-protected FIFO of @ref TrackingIngestItem with
 * drop-on-overflow semantics (ADR 0004 §10; Task 06.0 subtask 06).
 *
 * Modelled on `analytics::BoundedClickEventQueue` but a **separate** type over
 * a different item: it decouples the public ingest handler (producer, on the
 * `io_context` thread) from @ref TrackingIngestWorker (consumer, on its own
 * thread). Once at capacity, @ref try_enqueue drops the new item rather than
 * blocking the producer or evicting an existing one, so a tracking flood never
 * blocks a request thread and never out-competes admin writes (D5 / T-207).
 *
 * Thread-safety: every method is safe to call concurrently from any thread; all
 * access to the deque and counters is guarded by @ref m_mutex_.
 */
class BoundedTrackingQueue
{
public:
    /**
     * @brief Constructs an empty queue with a fixed capacity.
     * @param capacity Maximum buffered items; not adjustable after
     * construction.
     * @throws std::invalid_argument if @p capacity is `0`.
     */
    explicit BoundedTrackingQueue(std::size_t capacity);

    /**
     * @brief Attempts to buffer @p item without blocking (move-in).
     * @param item The item to move into the queue; left moved-from on
     * @ref EnqueueResult::enqueued, discarded otherwise.
     * @return @ref EnqueueResult::enqueued when there was room and the move
     * succeeded; @ref EnqueueResult::dropped_full when the queue was already at
     * capacity or the move threw (the exception is swallowed, never
     * propagated).
     */
    EnqueueResult try_enqueue(TrackingIngestItem item) noexcept;

    /**
     * @brief Attempts to dequeue one item without blocking.
     * @param[out] out Receives the item on success; left unmodified on failure.
     * @return `true` when an item was dequeued; `false` when the queue was
     * empty.
     */
    bool try_dequeue(TrackingIngestItem& out) noexcept;

    /**
     * @brief Dequeues one item, blocking until one is available, @p timeout
     * elapses, or @ref notify_stop is called.
     * @param[out] out Receives the item on success; left unmodified otherwise.
     * @param timeout Maximum time to wait.
     * @return `true` when an item was dequeued before the timeout; `false` on
     * timeout or when @ref notify_stop woke this call with an empty queue.
     */
    bool wait_dequeue(TrackingIngestItem& out,
                      std::chrono::milliseconds timeout) noexcept;

    /**
     * @brief Wakes every thread blocked in @ref wait_dequeue so a stopping
     * worker exits promptly instead of waiting out its full timeout.
     */
    void notify_stop() noexcept;

    /**
     * @brief Returns a point-in-time snapshot of depth and lifetime counters.
     * @return The current @ref QueueStats.
     */
    QueueStats get_stats() const noexcept;

private:
    ///< Maximum buffered items; fixed at construction, read without the lock.
    const std::size_t m_capacity_;

    ///< Guards @ref m_queue_, the counters, and @ref m_stop_. `mutable` so
    ///< @ref get_stats (a `const` method) can lock it.
    mutable std::mutex m_mutex_;

    ///< Signalled on enqueue or @ref notify_stop; waited on with @ref m_mutex_.
    std::condition_variable m_cv_;

    ///< FIFO buffer; its size never exceeds @ref m_capacity_.
    std::deque<TrackingIngestItem> m_queue_;

    ///< Lifetime count of items successfully buffered; never reset.
    std::uint64_t m_enqueued_total_ = 0;

    ///< Lifetime count of items dropped on overflow; never reset.
    std::uint64_t m_dropped_total_ = 0;

    ///< Set by @ref notify_stop so blocked @ref wait_dequeue calls return
    ///< `false` on an empty queue instead of waiting out their timeout.
    bool m_stop_ = false;
};

}  // namespace tracking
}  // namespace url_shortener
