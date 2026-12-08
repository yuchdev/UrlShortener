#include <algorithm>
#include <chrono>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include "url_shortener/tracking/tracking_ingest_worker.hpp"

#include "url_shortener/analytics/click_event_sanitizer.hpp"
#include "url_shortener/analytics/identity_hasher.hpp"
#include "url_shortener/app/link_command_service.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/fingerprint/fingerprint_envelope.hpp"
#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/i_fingerprint_provider.hpp"
#include "url_shortener/fingerprint/risk_score.hpp"
#include "url_shortener/fingerprint/suspicion_analyzer.hpp"
#include "url_shortener/observability/logger_factory.hpp"
#include "url_shortener/storage/i_fingerprint_repository.hpp"
#include "url_shortener/storage/i_ip_address_repository.hpp"
#include "url_shortener/storage/i_tracking_event_repository.hpp"
#include "url_shortener/storage/i_visitor_profile_repository.hpp"
#include "url_shortener/storage/identity_id.hpp"
#include "url_shortener/tracking/bounded_tracking_queue.hpp"

namespace url_shortener
{
namespace tracking
{

namespace
{

namespace fp = url_shortener::fingerprint;

///< Maximum stored `referrer_bounded` length (G4 / T-212); the reduction is
///< origin-only + control-stripped, then capped here.
constexpr std::size_t k_referrer_cap = 256;

///< Transient user-agent cap (never stored; used only for the client-hint rule;
///< T-211).
constexpr std::size_t k_user_agent_cap = 512;

/**
 * @brief Logs a values-free reason (never any raw IP/UA/payload/visitor id;
 * T-211).
 * @param reason A fixed reason code (no interpolated input).
 */
void log_drop(const char* reason)
{
    observability::LoggerFactory::Component("tracking_worker")
        .warn(reason, {{"component", "tracking_worker"}});
}

/**
 * @brief The confidence ceiling for an identity, keyed on VERIFICATION rather
 * than the provider label (close-review H2 / D1 / T-204).
 *
 * A `fingerprint_pro` identity only earns the verified ceiling when it was
 * genuinely server-verified; a client-asserted `fingerprint_pro`
 * (@p pro_verified `false`) is capped at the unverified ceiling exactly like
 * `thumbmark`. This milestone @p pro_verified is always `false` (no outbound
 * HTTP; T-216), so Pro is always capped low here.
 * @param provider The parsed provider enum.
 * @param pro_verified `true` only when a live Pro result server-verified the
 * identity.
 * @return The ceiling constant in `[0,1]`.
 */
double ceiling_for(fp::FingerprintProvider provider, bool pro_verified)
{
    switch (provider) {
        case fp::FingerprintProvider::thumbmark:
            return fp::k_thumbmark_confidence_ceiling;
        case fp::FingerprintProvider::fingerprint_pro:
            return pro_verified ? fp::k_pro_verified_confidence_ceiling
                                : fp::k_pro_unverified_confidence_ceiling;
        case fp::FingerprintProvider::noop:
            break;
    }
    return 0.0;
}

/**
 * @brief Runs @p write once, retrying a single time after a short backoff on
 * failure (D5 / T-207: yield the lock, then drop rather than block).
 * @param write The write to attempt; returns `true` on success.
 * @return `true` when the write (or its one retry) succeeded.
 */
bool with_retry(const std::function<bool()>& write)
{
    if (write()) {
        return true;
    }
    std::this_thread::sleep_for(TrackingIngestWorker::k_retry_backoff);
    return write();
}

}  // namespace

TrackingIngestWorker::TrackingIngestWorker(
    BoundedTrackingQueue& queue,
    storage::IVisitorProfileRepository& visitors,
    storage::IFingerprintRepository& fingerprints,
    storage::IIpAddressRepository& ips,
    storage::ITrackingEventRepository& events,
    const analytics::IdentityHasher& hasher,
    const fp::FingerprintNormalizer& normalizer,
    const fp::SuspicionAnalyzer& analyzer,
    app::ILinkStore& link_store,
    const IClock& clock,
    std::size_t batch_size,
    std::chrono::milliseconds flush_interval)
    : m_queue_(queue)
    , m_visitors_(visitors)
    , m_fingerprints_(fingerprints)
    , m_ips_(ips)
    , m_events_(events)
    , m_hasher_(hasher)
    , m_normalizer_(normalizer)
    , m_analyzer_(analyzer)
    , m_link_store_(link_store)
    , m_clock_(clock)
    , m_batch_size_(batch_size)
    , m_flush_interval_(flush_interval)
{
    // Belt-and-suspenders (T-177): the startup gate already refuses to
    // construct the worker without a usable salt, but never produce
    // weakly-keyed identity hashes even if that gate is bypassed. The salt is
    // never logged.
    if (!hasher.usable()) {
        throw std::invalid_argument(
            "TrackingIngestWorker requires a usable IdentityHasher");
    }
    if (batch_size == 0) {
        throw std::invalid_argument(
            "TrackingIngestWorker batch_size must be > 0");
    }
}

TrackingIngestWorker::~TrackingIngestWorker()
{
    stop();
}

void TrackingIngestWorker::start()
{
    if (m_state_.load() == TrackingWorkerState::running) {
        return;
    }
    m_state_.store(TrackingWorkerState::running);
    m_thread_ = std::thread(&TrackingIngestWorker::run, this);
}

void TrackingIngestWorker::stop()
{
    if (m_state_.load() == TrackingWorkerState::stopped
        && !m_thread_.joinable())
    {
        return;
    }
    m_state_.store(TrackingWorkerState::stopping);
    m_queue_.notify_stop();
    if (m_thread_.joinable()) {
        m_thread_.join();
    }
    m_state_.store(TrackingWorkerState::stopped);
}

TrackingWorkerState TrackingIngestWorker::state() const noexcept
{
    return m_state_.load();
}

TrackingWorkerMetrics& TrackingIngestWorker::metrics() noexcept
{
    return m_metrics_;
}

void TrackingIngestWorker::run()
{
    while (m_state_.load() == TrackingWorkerState::running) {
        const std::size_t drained = flush_once();
        // D5 / T-207: yield the shared single-writer lock between batches. A
        // full batch (drained == batch_size) means there was at least a whole
        // batch of work waiting — sustained load, the starvation condition — so
        // we yield at least k_min_contended_yield (250 ms): a window wider than
        // SQLite's busy handler's longest ~100 ms sleep, so a waiting admin
        // login/session/audit write always lands in it instead of missing every
        // too-short gap and timing out. A partial batch (the queue emptied
        // mid-drain) is light load and keeps the configured flush_interval so
        // ingestion is not slowed. The full-batch signal is non-racy, unlike
        // sampling queue depth after the batch (which can momentarily read 0
        // under a flood). The worker holds no write connection or open
        // transaction while it waits (every repo commits and releases its lock
        // per call).
        const bool under_sustained_load = drained == m_batch_size_;
        wait_between_batches(
            next_wait_interval(m_flush_interval_, under_sustained_load));
    }
    // Final drain after stop() so buffered items are not silently lost on an
    // orderly shutdown (best-effort; mirrors AnalyticsWorker).
    TrackingIngestItem item;
    while (m_queue_.try_dequeue(item)) {
        process_one_guarded(item);
    }
}

std::chrono::milliseconds TrackingIngestWorker::next_wait_interval(
    std::chrono::milliseconds flush_interval,
    bool under_sustained_load) noexcept
{
    // Under sustained load (a full batch was drained) the window must be at
    // least k_min_contended_yield so a waiting admin writer cannot miss every
    // window; a partial batch (light load) uses the configured cadence
    // verbatim.
    if (under_sustained_load) {
        return std::max(flush_interval, k_min_contended_yield);
    }
    return flush_interval;
}

void TrackingIngestWorker::wait_between_batches(std::chrono::milliseconds wait)
{
    const auto deadline = std::chrono::steady_clock::now() + wait;
    // Sleep in short slices so stop() interrupts within a few ms rather than
    // the full interval; the worker touches no write connection while it waits.
    while (m_state_.load() == TrackingWorkerState::running) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline
                                                                  - now);
        std::this_thread::sleep_for(
            std::min(remaining, std::chrono::milliseconds(5)));
    }
}

std::size_t TrackingIngestWorker::flush_once()
{
    TrackingIngestItem item;
    // Block up to the flush interval for the first item (bounds the write
    // rate); then drain any remainder already buffered up to the batch size.
    if (!m_queue_.wait_dequeue(item, m_flush_interval_)) {
        return 0;
    }
    std::size_t drained = 0;
    process_one_guarded(item);
    ++drained;
    while (drained < m_batch_size_ && m_queue_.try_dequeue(item)) {
        process_one_guarded(item);
        ++drained;
    }
    return drained;
}

void TrackingIngestWorker::process_one_guarded(const TrackingIngestItem& item)
{
    // Last-resort containment: the repositories already map expected failures
    // to bool + *error, but an unexpected throw (id generation, hashing, an
    // exotic backend error) must never escape the worker thread and terminate
    // the server (D5 / T-207). Drop + count + log a values-free reason (T-211).
    try {
        process_one(item);
    } catch (const std::exception&) {
        m_metrics_.dropped_backend_fail.fetch_add(1, std::memory_order_relaxed);
        log_drop("tracking item dropped: unexpected error during processing");
    } catch (...) {
        m_metrics_.dropped_backend_fail.fetch_add(1, std::memory_order_relaxed);
        log_drop("tracking item dropped: unexpected error during processing");
    }
}

void TrackingIngestWorker::process_one(const TrackingIngestItem& item)
{
    m_metrics_.processed.fetch_add(1, std::memory_order_relaxed);

    // 1. Best-effort slug resolution against the PUBLIC link store (never
    //    admin_auth.db). Drop a slug that does not resolve to a live link so
    //    the identity graph is never polluted by arbitrary posted slugs
    //    (T-208/T-210).
    const std::optional<Link> link = m_link_store_.findBySlug(item.slug);
    if (!link.has_value() || link->deleted_at.has_value() || !link->enabled) {
        m_metrics_.dropped_unresolved_slug.fetch_add(1,
                                                     std::memory_order_relaxed);
        return;
    }
    const std::string link_id = link->id;

    // 2. Normalize the raw provider payload (the one place provider JSON is
    //    parsed; contract C1). The provider scalar fields are set here; only
    //    the normalizer parses the JSON.
    fp::FingerprintProvider provider = fp::FingerprintProvider::noop;
    fp::parse_provider(item.provider, &provider);
    fp::ProviderOutcome outcome;
    outcome.provider = provider;
    outcome.raw_payload = item.raw_payload;
    // No server verification this run (no outbound HTTP; T-216): a client-
    // asserted fingerprint_pro is unverified, so both its confidence ceiling
    // and the analyzer's critical cap treat it as unverified identity (H2).
    outcome.pro_verified = false;
    outcome.confidence_ceiling = ceiling_for(provider, outcome.pro_verified);

    fp::ClientFingerprintEnvelope env;
    std::string nerr;
    if (!m_normalizer_.normalize(outcome, &env, &nerr)) {
        m_metrics_.dropped_normalize_fail.fetch_add(1,
                                                    std::memory_order_relaxed);
        log_drop("tracking item dropped: provider payload failed to normalize");
        return;
    }

    const long long occurred_at =
        std::chrono::duration_cast<std::chrono::seconds>(
            m_clock_.now().time_since_epoch())
            .count();

    // 3. Coarsen + domain-separated HMAC from the RAW values the worker holds;
    //    never a client-sent *_hash (G1 / T-206). ip_hash is over the COARSE
    //    value so a salt leak reveals at most the /24//48 (T-169).
    const std::string coarse =
        analytics::IdentityHasher::coarsenIp(item.peer_ip);
    const std::string visitor_hash = env.visitor_id_value.empty()
        ? std::string()
        : m_hasher_.hash(analytics::IdentityHasher::Kind::visitor,
                         env.visitor_id_value);
    const std::string fp_hash = env.fingerprint_value.empty()
        ? std::string()
        : m_hasher_.hash(analytics::IdentityHasher::Kind::fingerprint,
                         env.fingerprint_value);
    const std::string ip_hash = coarse.empty()
        ? std::string()
        : m_hasher_.hash(analytics::IdentityHasher::Kind::ip, coarse);

    std::string e;

    // 4. Reconcile existing identity rows by their HMAC join keys (mint stable
    //    surrogate ids for new rows). Two posts of the same raw value collide
    //    onto one row only via the server HMAC (T-206).
    storage::FingerprintRecord existing_fp;
    bool fp_found = false;
    if (!fp_hash.empty()) {
        m_fingerprints_.GetByFingerprintHash(
            fp_hash, &existing_fp, &fp_found, &e);
    }

    std::string visitor_id;
    if (fp_found && !existing_fp.visitor_profile_id.empty()) {
        visitor_id = existing_fp.visitor_profile_id;
    }
    else if (!visitor_hash.empty()) {
        std::string vid;
        bool vfound = false;
        if (m_fingerprints_.FindVisitorIdByVisitorHash(
                visitor_hash, &vid, &vfound, &e)
            && vfound && !vid.empty())
        {
            visitor_id = vid;
        }
    }
    const bool has_identity = !fp_hash.empty() || !visitor_hash.empty();
    if (visitor_id.empty() && has_identity) {
        visitor_id = storage::generateIdentityId();
    }

    storage::VisitorProfileRecord vrec;  // pre-event counters (zero when new)
    bool visitor_existed = false;
    if (!visitor_id.empty()) {
        bool found = false;
        if (m_visitors_.GetById(visitor_id, &vrec, &found, &e) && found) {
            visitor_existed = true;
        }
        else {
            vrec = storage::VisitorProfileRecord();
            vrec.id = visitor_id;
            vrec.first_seen_at = occurred_at;
        }
    }

    storage::IpRecord existing_ip;
    bool ip_found = false;
    std::string ip_id;
    if (!ip_hash.empty()) {
        m_ips_.GetByIpHash(ip_hash, &existing_ip, &ip_found, &e);
        ip_id = ip_found ? existing_ip.id : storage::generateIdentityId();
    }

    std::string fp_id;
    if (!fp_hash.empty()) {
        fp_id = fp_found ? existing_fp.id : storage::generateIdentityId();
    }

    // A new fingerprint for a known visitor that already has >=1 fingerprint is
    // a server-observed regeneration (corroborating signal; D1 / T-204).
    const bool regeneration_detected = !fp_hash.empty() && !fp_found
        && visitor_existed && vrec.known_fingerprint_count > 0;

    // 5. Assemble the SuspicionContext from pre-event stored counters and
    // score.
    //    Counter -> reason mapping (coordinator note): the distinct-fingerprint
    //    counter feeds the fingerprints reason, the distinct-IP counter feeds
    //    the IPs reason, the regeneration counter feeds the regeneration
    //    reason, and the stored redirect volumes feed high_activity_device.
    fp::SuspicionContext ctx;
    ctx.envelope = env;
    ctx.user_agent = item.user_agent.size() > k_user_agent_cap
        ? item.user_agent.substr(0, k_user_agent_cap)
        : item.user_agent;
    std::string referrer_bounded =
        analytics::ClickEventSanitizer::ReduceReferrer(item.referrer);
    if (referrer_bounded.size() > k_referrer_cap) {
        referrer_bounded = referrer_bounded.substr(0, k_referrer_cap);
    }
    ctx.referrer = referrer_bounded;
    ctx.ip_coarse = coarse;
    ctx.visitor_known_fingerprint_count = vrec.known_fingerprint_count;
    ctx.visitor_known_ip_count = vrec.known_ip_count;
    ctx.visitor_regeneration_attempt_count = vrec.regeneration_attempt_count;
    ctx.visitor_redirect_count = vrec.redirect_count;
    ctx.ip_redirect_count = ip_found ? existing_ip.redirect_count : 0;
    ctx.fingerprint_redirect_count = fp_found ? existing_fp.redirect_count : 0;
    ctx.regeneration_detected = regeneration_detected;
    // recent_* bounded-window figures and the UA/timezone-geo mismatch flags
    // are not derived in this task (no recent-window query, no geo lookup);
    // they stay zero/false. Documented limitation (subtask 06).

    const fp::SuspicionResult result = m_analyzer_.evaluate(ctx);
    const std::string risk_level = fp::to_string(result.risk_level);

    // 6. Persist (best-effort, bounded single retry). Risk columns and counters
    //    are written ONLY from analyzer output / additive deltas, never a
    //    client value (T-180).
    bool ok = true;

    if (!visitor_id.empty()) {
        storage::VisitorProfileRecord vr = vrec;  // keep pre-event counters
        vr.id = visitor_id;
        vr.last_seen_at = occurred_at;
        vr.current_risk_score = result.risk_score;
        vr.current_risk_level = risk_level;
        if (!fp_id.empty() && vr.primary_fingerprint_id.empty()) {
            vr.primary_fingerprint_id = fp_id;
        }
        ok = with_retry([&] { return m_visitors_.Upsert(vr, &e); }) && ok;

        // Distinct counters mean "distinct for THIS visitor" (T-defect 2), not
        // "new to the whole table": bump only when this visitor has no prior
        // stored event for the fingerprint / network. A bounded LIMIT 1
        // existence probe per event (the current event is inserted only at the
        // end of process_one, so it is never counted against itself). This
        // keeps `known_fingerprint_count` / `known_ip_count` equal to the
        // visitor's related-list totals and feeds
        // `many_fingerprints_from_same_ip` / `many_ips_for_same_fingerprint`
        // the counters their names imply.
        bool fp_seen_before = false;
        if (!fp_id.empty()) {
            m_events_.HasVisitorFingerprintEvent(
                visitor_id, fp_id, &fp_seen_before, &e);
        }
        bool ip_seen_before = false;
        if (!ip_id.empty()) {
            m_events_.HasVisitorIpEvent(visitor_id, ip_id, &ip_seen_before, &e);
        }

        storage::VisitorCounterDelta delta;
        delta.redirect_count = 1;
        delta.known_fingerprint_count =
            (!fp_id.empty() && !fp_seen_before) ? 1 : 0;
        delta.known_ip_count = (!ip_id.empty() && !ip_seen_before) ? 1 : 0;
        delta.regeneration_attempt_count = regeneration_detected ? 1 : 0;
        delta.last_seen_at = occurred_at;
        bool bumped = false;
        ok = with_retry(
                 [&]
                 {
                     return m_visitors_.BumpCounters(
                         visitor_id, delta, &bumped, &e);
                 })
            && ok;
    }

    if (!fp_id.empty()) {
        storage::FingerprintRecord fr =
            fp_found ? existing_fp : storage::FingerprintRecord();
        fr.id = fp_id;
        fr.visitor_profile_id = visitor_id;
        // Always the allowlisted/configured provider, never a free client
        // string (T-212); env.provider was stamped from the configured
        // provider.
        fr.provider = fp::to_string(env.provider);
        fr.confidence = env.confidence;
        if (!fp_found) {
            fr.first_seen_at = occurred_at;
            fr.redirect_count = 0;
        }
        fr.last_seen_at = occurred_at;
        fr.redirect_count += 1;  // additive (no BumpCounters on this port)
        fr.current_risk_score = result.risk_score;
        fr.current_risk_level = risk_level;
        // Persist the analyzer's reason codes so `fingerprint.get` returns them
        // (T-defect 1: the handler previously wrote a literal empty array and
        // the worker dropped these). The reason set is the fixed, allowlisted
        // 16 snake_case labels (never a free string); the latest event's
        // reasons win.
        fr.risk_reasons.clear();
        fr.risk_reasons.reserve(result.risk_reasons.size());
        for (const fp::RiskReason reason : result.risk_reasons) {
            fr.risk_reasons.push_back(fp::to_string(reason));
        }
        fr.fingerprint_hash = fp_hash;
        fr.visitor_id_hash = visitor_hash;
        ok = with_retry([&] { return m_fingerprints_.Upsert(fr, &e); }) && ok;

        // One row per already-allowlisted/bounded signal (stored verbatim).
        for (const fp::NormalizedSignal& sig : env.persisted_signals) {
            storage::FingerprintSignal s;
            s.name = sig.name;
            s.value = sig.value;
            m_fingerprints_.AppendSignal(fp_id, s, occurred_at, &e);
        }
        if (regeneration_detected) {
            m_fingerprints_.RecordRegeneration(
                visitor_id, fp_id, occurred_at, &e);
        }
    }

    if (!ip_id.empty()) {
        storage::IpRecord ir = ip_found ? existing_ip : storage::IpRecord();
        ir.id = ip_id;
        ir.ip_coarse = coarse;
        if (!ip_found) {
            ir.first_seen_at = occurred_at;
            ir.redirect_count = 0;
        }
        ir.last_seen_at = occurred_at;
        ir.redirect_count += 1;
        ir.current_risk_score = result.risk_score;
        ir.current_risk_level = risk_level;
        ir.ip_hash = ip_hash;
        ok = with_retry([&] { return m_ips_.Upsert(ir, &e); }) && ok;
    }

    storage::TrackingEventRecord te;
    te.id = storage::generateIdentityId();
    te.slug = item.slug;
    te.link_id = link_id;
    te.visitor_profile_id = visitor_id;
    te.fingerprint_id = fp_id;
    te.ip_id = ip_id;
    te.risk_score = result.risk_score;
    te.risk_level = risk_level;
    te.referrer_bounded = referrer_bounded;
    te.occurred_at = occurred_at;
    ok = with_retry([&] { return m_events_.Insert(te, &e); }) && ok;

    if (ok) {
        m_metrics_.written.fetch_add(1, std::memory_order_relaxed);
    }
    else {
        m_metrics_.dropped_backend_fail.fetch_add(1, std::memory_order_relaxed);
        log_drop("tracking item dropped: identity-store write failed");
    }
}

}  // namespace tracking
}  // namespace url_shortener
