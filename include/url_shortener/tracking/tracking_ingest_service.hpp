#pragma once

#include <atomic>
#include <cstdint>

#include "url_shortener/tracking/bounded_tracking_queue.hpp"
#include "url_shortener/tracking/tracking_item.hpp"

namespace url_shortener
{
namespace tracking
{

/**
 * @brief Count-only ingest metrics for the public tracking front end (T-213).
 *
 * Every counter is a plain lifetime total with a fixed meaning and **no**
 * identifying label (no peer, slug, payload, or any PII, T-211). A flood is
 * observable purely from the counts.
 */
struct TrackingIngestMetrics
{
    ///< POSTs accepted for best-effort processing (buffered into the queue).
    std::atomic<std::uint64_t> accepted {0};

    ///< POSTs dropped because the queue was full (drop-on-overflow; T-209).
    std::atomic<std::uint64_t> dropped_overflow {0};

    ///< POSTs rejected at validation (bad Content-Type/body/slug/provider/
    ///< timestamp) before enqueue; a generic 4xx that reflects no input.
    std::atomic<std::uint64_t> rejected {0};

    ///< POSTs throttled (per-peer over-limit) before enqueue.
    std::atomic<std::uint64_t> throttled {0};

    ///< POSTs dropped by the GPC/DNT backstop (accepted response, no enqueue;
    ///< D2 / T-214).
    std::atomic<std::uint64_t> consent_dropped {0};
};

/**
 * @brief The thin, database-free front end a public tracking handler calls to
 * hand a validated @ref TrackingIngestItem to the write pipeline (ADR 0004 §10/
 * §13; Task 06.0 subtask 03).
 *
 * It owns a reference to the @ref BoundedTrackingQueue (subtask 06) and nothing
 * else: it opens no connection, reads no repository, computes no hash, and
 * resolves no slug — all of that runs on the worker thread behind the queue. It
 * carries only the count-only ingest metrics. This is the one shared state the
 * handler references besides `ServerConfig`, so the public request path never
 * touches `admin_auth.db` (ADR 0004 §10, amended 2026-12-04).
 *
 * Lifetime: the queue is borrowed by reference and must outlive this service.
 * Thread-safety: @ref enqueue is safe to call concurrently from every request
 * thread (the queue and the atomic counters are each internally synchronised).
 */
class TrackingIngestService
{
public:
    /**
     * @brief Binds the front end to its queue (borrowed; must outlive this
     * service).
     * @param queue The bounded ingest queue the worker drains.
     */
    explicit TrackingIngestService(BoundedTrackingQueue& queue);

    /**
     * @brief Buffers @p item for best-effort processing (move-in).
     *
     * Success means "accepted for best-effort processing", never "persisted":
     * the slug's existence/state and every write happen later on the worker. A
     * full queue drops the item silently and still reports a non-committal
     * outcome to the caller so the public response is identical whether the
     * item was buffered or dropped (no oracle; subtask 03 req 7).
     * @param item The validated item to move into the queue.
     * @return `true` when the item was buffered; `false` on drop/overflow.
     */
    bool enqueue(TrackingIngestItem item);

    /**
     * @brief The count-only ingest metrics (observed by the metrics endpoint;
     * never carries a label).
     * @return A reference to the live metrics.
     */
    TrackingIngestMetrics& metrics() noexcept;

    /**
     * @brief The count-only ingest metrics (const view).
     * @return A const reference to the live metrics.
     */
    const TrackingIngestMetrics& metrics() const noexcept;

private:
    ///< The bounded ingest queue; borrowed, must outlive this service.
    BoundedTrackingQueue& m_queue_;

    ///< Count-only ingest metrics; no identifying labels (T-211/T-213).
    TrackingIngestMetrics m_metrics_;
};

/**
 * @brief Installs the process-wide tracking ingest front end the public router
 * reads to register and serve the tracking routes (one composition root).
 *
 * Set once at startup by the composition root (`src/main.cpp`, via
 * `HttpServer`)
 * **before** the first request is served; passing `nullptr` (the default when
 * tracking is off) leaves the routes unregistered so a tracking POST answers
 * exactly like an unmatched route (subtask 03 req 1; T-217). Not thread-safe
 * against a concurrent request; call it before serving begins.
 * @param service The front end to install, or `nullptr` to disable tracking.
 */
void set_global_tracking_ingest_service(
    TrackingIngestService* service) noexcept;

/**
 * @brief Returns the installed process-wide tracking ingest front end, or
 * `nullptr` when tracking is off.
 * @return The installed @ref TrackingIngestService, or `nullptr`.
 */
TrackingIngestService* global_tracking_ingest_service() noexcept;

}  // namespace tracking
}  // namespace url_shortener
