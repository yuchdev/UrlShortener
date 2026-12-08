#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>

#include "url_shortener/tracking/tracking_item.hpp"

class IClock;

namespace url_shortener
{
namespace analytics
{
class IdentityHasher;
}
namespace app
{
class ILinkStore;
}
namespace fingerprint
{
class FingerprintNormalizer;
class SuspicionAnalyzer;
}  // namespace fingerprint
namespace storage
{
class IVisitorProfileRepository;
class IFingerprintRepository;
class IIpAddressRepository;
class ITrackingEventRepository;
}  // namespace storage

namespace tracking
{

class BoundedTrackingQueue;

/**
 * @brief Lifecycle state of a @ref TrackingIngestWorker's background thread
 * (mirrors `analytics::AnalyticsWorkerState`).
 */
enum class TrackingWorkerState
{
    ///< Initial state and the state after @ref TrackingIngestWorker::stop has
    ///< joined the thread.
    stopped,

    ///< @ref TrackingIngestWorker::start has spawned the thread and it is
    ///< draining the queue.
    running,

    ///< @ref TrackingIngestWorker::stop requested shutdown; the thread is
    ///< exiting.
    stopping
};

/**
 * @brief Count-only observability counters for the write pipeline
 * (T-211/T-213).
 *
 * Every counter is a lifetime total with a fixed meaning and **no** identifying
 * label (no peer/slug/payload/visitor id). A flood is observable from the
 * counts without any PII.
 */
struct TrackingWorkerMetrics
{
    ///< Items dequeued and processed (resolved or dropped).
    std::atomic<std::uint64_t> processed {0};

    ///< Items dropped because the slug did not resolve to a live link
    ///< (no identity-graph pollution; T-208/T-210).
    std::atomic<std::uint64_t> dropped_unresolved_slug {0};

    ///< Items dropped because the provider payload failed to normalize
    ///< (bad JSON / bound violation; G6 / T-209).
    std::atomic<std::uint64_t> dropped_normalize_fail {0};

    ///< Items dropped because a backend write failed after the bounded retry.
    std::atomic<std::uint64_t> dropped_backend_fail {0};

    ///< Items that produced a persisted `tracking_event` row.
    std::atomic<std::uint64_t> written {0};
};

/**
 * @brief The off-`io_context` write pipeline that drains the ingest queue and
 * persists normalized, risk-scored, hash-only rows into the Task 05.0 identity/
 * tracking tables (ADR 0004 §10, amended 2026-12-04; Task 06.0 subtask 06).
 *
 * Mirrors the analytics pipeline (`BoundedClickEventQueue` + `AnalyticsWorker`)
 * but is an **independent** queue + worker over the admin identity store, so
 * the click-event hot path and the `commands__80` isolation surface are
 * untouched. It runs on its **own** `std::thread`, off the public `io_context`,
 * and is the only thing that opens/holds the write connections; the public
 * request path never touches `admin_auth.db`.
 *
 * **Batched, rate-bounded drain (D5 / G7 / T-207).** Each cycle drains at most
 * `batch_size` items into one transaction, then waits `flush_interval` before
 * the next cycle (bounding the write rate), so under a tracking flood it yields
 * the single-writer lock (the write repos' short `busy_timeout` + a single 100
 * ms retry) and drops rather than starving admin login/session/audit writes.
 *
 * **Hash-only, server-side (G1 / T-206).** Every stored `*_hash` is computed by
 * `analytics::IdentityHasher` from the raw values the normalizer extracted; no
 * client-sent field is ever a join key. No raw IP/UA/payload/visitor id/salt is
 * persisted, logged, put in a metric label, or returned, on any path.
 *
 * Lifetime: every collaborator is borrowed by reference and must outlive the
 * worker (the composition root declares the worker so its destructor — which
 * calls @ref stop and joins the thread — runs before the repos/queue it borrows
 * are destroyed). Thread-safety: @ref start / @ref stop are serialized by the
 * single composition-root lifecycle; @ref state is atomic; @ref flush_once is a
 * synchronous test seam.
 */
class TrackingIngestWorker
{
public:
    ///< Fixed bounded-retry count on a write that hits the single-writer lock
    ///< (D5 / T-207); after this the batch is dropped rather than blocking.
    static constexpr int k_retry_attempts = 1;

    ///< Fixed backoff before the single retry.
    static constexpr std::chrono::milliseconds k_retry_backoff {100};

    ///< Minimum time the worker yields the shared single-writer lock after a
    ///< batch that **filled completely** (`drained == batch_size` — there was
    ///< at least a whole batch of work waiting, i.e. sustained load, exactly
    ///< the admin-login starvation condition; D5 / T-207). A full batch is the
    ///< non-racy signal; a post-drain queue-depth sample can momentarily read 0
    ///< under a flood and is not used (see @ref next_wait_interval).
    ///<
    ///< Chosen comfortably larger than SQLite's default busy handler's longest
    ///< per-attempt sleep (~100 ms): a competing writer (admin
    ///< login/session/audit append) that is parked mid-sleep inside its busy
    ///< handler is still guaranteed a contention-free lock-acquisition window
    ///< wider than that sleep, so it can never miss every window and wait out
    ///< its full 5 s `busy_timeout`. The bound must hold for ANY accepted
    ///< `--fingerprint-tracking-flush-interval-ms` (validated only as `> 0`, so
    ///< as small as 1 ms); a 5 ms configured interval would otherwise leave a
    ///< window far shorter than the busy handler's sleep and starve logins.
    ///< Applied ONLY under contention: a batch that drained the queue uses the
    ///< configured `flush_interval` unchanged, so light-load ingestion (e.g.
    ///< the Playwright 50 ms backend) is never slowed.
    static constexpr std::chrono::milliseconds k_min_contended_yield {250};

    /**
     * @brief Computes the inter-batch yield duration from the configured
     * cadence and whether the batch left work behind (D5 / T-207).
     *
     * This is the pure, side-effect-free core of the write-rate bound, exposed
     * as a static so it can be pinned deterministically by a unit test without
     * reproducing a timing-sensitive flood.
     * @param flush_interval The configured drain cadence (`> 0`).
     * @param under_sustained_load `true` when the batch drained a full
     * `batch_size` (there was at least a whole batch of work waiting — the
     * sustained-load / starvation condition). @ref run derives this from
     * @ref flush_once's drained count rather than sampling the queue depth
     * after the batch: a full batch is a non-racy signal, whereas a post-drain
     * depth sample can momentarily read 0 under a flood (producer briefly
     * descheduled) and wrongly pick the short cadence.
     * @return @p flush_interval when the batch did not fill (light load);
     * otherwise `max(flush_interval, k_min_contended_yield)` so a contended
     * cadence always yields at least @ref k_min_contended_yield regardless of
     * how small the configured interval is.
     */
    static std::chrono::milliseconds next_wait_interval(
        std::chrono::milliseconds flush_interval,
        bool under_sustained_load) noexcept;

    /**
     * @brief Binds the worker to its collaborators (all borrowed; each must
     * outlive the worker). Starts in @ref TrackingWorkerState::stopped.
     * @param queue The ingest queue drained each cycle.
     * @param visitors Visitor-profile write/read port.
     * @param fingerprints Fingerprint write/read port.
     * @param ips IP-address write/read port.
     * @param events Tracking-event write port.
     * @param hasher Domain-separated identity hasher; **must** report
     * `usable()==true` (asserted at construction — the startup gate guarantees
     * it; T-177).
     * @param normalizer The sole provider-JSON parser (contract C1).
     * @param analyzer The deterministic suspicion engine.
     * @param link_store The public link store for best-effort slug resolution
     * (never `admin_auth.db`).
     * @param clock Injected clock stamping `occurred_at`/`last_seen_at`
     * (a `ManualClock` in tests).
     * @param batch_size Max items drained per transaction (`> 0`; default 32).
     * @param flush_interval Drain cadence bounding the write rate (default
     * 500 ms).
     * @throws std::invalid_argument if `hasher.usable()` is `false` or
     * `batch_size == 0` (belt-and-suspenders; the startup gate already prevents
     * both — T-177).
     */
    TrackingIngestWorker(BoundedTrackingQueue& queue,
                         storage::IVisitorProfileRepository& visitors,
                         storage::IFingerprintRepository& fingerprints,
                         storage::IIpAddressRepository& ips,
                         storage::ITrackingEventRepository& events,
                         const analytics::IdentityHasher& hasher,
                         const fingerprint::FingerprintNormalizer& normalizer,
                         const fingerprint::SuspicionAnalyzer& analyzer,
                         app::ILinkStore& link_store,
                         const IClock& clock,
                         std::size_t batch_size,
                         std::chrono::milliseconds flush_interval);

    /** @brief Calls @ref stop (joining the thread) before destruction. */
    ~TrackingIngestWorker();

    TrackingIngestWorker(const TrackingIngestWorker&) = delete;
    TrackingIngestWorker& operator=(const TrackingIngestWorker&) = delete;

    /** @brief Spawns the background drain thread. No-op if already running. */
    void start();

    /**
     * @brief Requests the thread stop, wakes the queue, and joins it. No-op if
     * not running.
     */
    void stop();

    /**
     * @brief The worker's current lifecycle state.
     * @return The atomic state (may be stale if another thread transitions it).
     */
    TrackingWorkerState state() const noexcept;

    /**
     * @brief Drains and processes one batch synchronously (test seam; same
     * shape as `AnalyticsWorker::FlushOnce`).
     *
     * Dequeues up to `batch_size` items (blocking up to `flush_interval` total
     * for the first), processes each through the per-item pipeline, and
     * returns. A no-op when nothing was dequeued before the deadline.
     * @return The number of items drained and processed this cycle (`0` when
     * the deadline elapsed with an empty queue, up to `batch_size`). @ref run
     * uses a full-batch return (`== batch_size`) as the non-racy sustained-load
     * signal for @ref next_wait_interval.
     */
    std::size_t flush_once();

    /**
     * @brief The count-only worker metrics.
     * @return A reference to the live metrics.
     */
    TrackingWorkerMetrics& metrics() noexcept;

private:
    /** @brief Background loop: calls @ref flush_once until stopped and drained.
     */
    void run();

    /**
     * @brief Sleeps up to @p wait between batches, waking early once the worker
     * is no longer running (D5 / T-207).
     *
     * This is the write-rate bound that makes the pipeline yield the shared
     * `admin_auth.db` single-writer lock between batches: during this wait the
     * worker holds no write connection or open transaction, so admin
     * login/session/audit writes always get a window to acquire the lock even
     * when the ingest queue stays saturated under a flood. Without it the drain
     * loop would re-acquire the writer back-to-back and starve auth for its
     * full `busy_timeout`. @ref run passes @ref next_wait_interval so the
     * window is at least @ref k_min_contended_yield whenever the batch left the
     * queue non-empty. The wait is sliced so @ref stop stays responsive.
     * @param wait The target wait duration for this cycle.
     */
    void wait_between_batches(std::chrono::milliseconds wait);

    /**
     * @brief Runs @ref process_one for one item with a last-resort guard so no
     * exception can ever escape the worker thread (a tracking write failure
     * must never terminate the server; D5 / T-207).
     *
     * The per-repository calls already map expected failures to `bool` + a
     * values-free `*error`; this guard additionally contains any unexpected
     * throw (e.g. an identity-id generation or hashing failure) at the item
     * boundary by counting a backend-fail drop and logging a values-free
     * reason.
     * @param item The dequeued ingest item.
     */
    void process_one_guarded(const TrackingIngestItem& item);

    /**
     * @brief Processes one dequeued item end-to-end (resolve → normalize →
     * hash → score → persist); best-effort, drops on any failure. May throw
     * only on an unexpected error; callers invoke it through @ref
     * process_one_guarded.
     * @param item The dequeued ingest item.
     */
    void process_one(const TrackingIngestItem& item);

    ///< The ingest queue; borrowed.
    BoundedTrackingQueue& m_queue_;

    ///< Visitor-profile port; borrowed.
    storage::IVisitorProfileRepository& m_visitors_;

    ///< Fingerprint port; borrowed.
    storage::IFingerprintRepository& m_fingerprints_;

    ///< IP-address port; borrowed.
    storage::IIpAddressRepository& m_ips_;

    ///< Tracking-event port; borrowed.
    storage::ITrackingEventRepository& m_events_;

    ///< Identity hasher (server-side HMAC); borrowed.
    const analytics::IdentityHasher& m_hasher_;

    ///< Provider-JSON normalizer; borrowed.
    const fingerprint::FingerprintNormalizer& m_normalizer_;

    ///< Suspicion engine; borrowed.
    const fingerprint::SuspicionAnalyzer& m_analyzer_;

    ///< Public link store for slug resolution; borrowed.
    app::ILinkStore& m_link_store_;

    ///< Injected clock; borrowed.
    const IClock& m_clock_;

    ///< Max items drained per transaction.
    std::size_t m_batch_size_;

    ///< Drain cadence bounding the write rate.
    std::chrono::milliseconds m_flush_interval_;

    ///< Current lifecycle state (atomic).
    std::atomic<TrackingWorkerState> m_state_ {TrackingWorkerState::stopped};

    ///< Background drain thread; joinable only between start() and stop().
    std::thread m_thread_;

    ///< Count-only worker metrics.
    TrackingWorkerMetrics m_metrics_;
};

}  // namespace tracking
}  // namespace url_shortener
