#include <algorithm>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

#include <url_shortener/app/link_record_codec.hpp>
#include <url_shortener/app/repository_link_store.hpp>
#include <url_shortener/core/utils.hpp>
#include <url_shortener/observability/logger_factory.hpp>
#include <url_shortener/storage/errors/cache_error.hpp>
#include <url_shortener/storage/errors/repo_error.hpp>
#include <url_shortener/storage/models/create_link_request.hpp>
#include <url_shortener/storage/models/link_record.hpp>

namespace url_shortener
{
namespace app
{
namespace
{

/**
 * @brief Logger component label used for every line this store emits.
 *
 * Kept as a single constant so the privacy rule (slug + error name
 * only, never values) is enforced at one place.
 */
constexpr char k_log_component[] = "app";

/**
 * @brief Stable error-name string for a `::RepoError`, safe to log.
 *
 * Mirrors `operator<<(std::ostream&, RepoError)` but without the
 * `RepoError::` prefix, so a failing read can be logged as a structured
 * field value. Never includes any record content.
 * @param e Repository error code to name.
 * @return A fixed, non-sensitive symbolic name (e.g. `"transient_failure"`).
 */
const char* repo_error_name(::RepoError e)
{
    switch (e) {
        case ::RepoError::none:
            return "none";
        case ::RepoError::not_found:
            return "not_found";
        case ::RepoError::already_exists:
            return "already_exists";
        case ::RepoError::invalid_argument:
            return "invalid_argument";
        case ::RepoError::transient_failure:
            return "transient_failure";
        case ::RepoError::permanent_failure:
            return "permanent_failure";
    }
    return "unknown";
}

/**
 * @brief Decodes a `::LinkRecord` into a `Link`, logging a slug-only
 * warning on failure.
 *
 * Wraps `record_to_link` so both read paths (`findBySlug`, `findById`)
 * share one fail-closed decode that never logs the (untrusted) record
 * content — only the slug and the codec error name (threat model
 * T-37).
 * @param record Record to decode (from any backend).
 * @param slug Slug to attribute a decode failure to in the log line.
 * @return The decoded link on success; `std::nullopt` when the codec
 * rejects the record, in which case `link_store_decode_failed` is
 * logged with the slug and the codec error name only.
 */
std::optional<Link> decode(const ::LinkRecord& record, const std::string& slug)
{
    Link link;
    std::string codec_error;
    if (record_to_link(record, &link, &codec_error)) {
        return link;
    }
    auto log = observability::LoggerFactory::Component(k_log_component);
    log.warn("link_store_decode_failed",
             {{"slug", slug}, {"error", codec_error}});
    return std::nullopt;
}

/**
 * @brief Translates a repository `::RepoError` into an `AppError`,
 * reusing the exact messages `LegacyLinkStore` emits.
 *
 * Shared by `create` and `update` so a backend swap leaves REST/CLI
 * error output byte-for-byte unchanged (contracts C3/C4). The two
 * callers never observe each other's codes in practice (`create`
 * cannot see `not_found`, `update` cannot see `already_exists`), so a
 * single mapping covers both without widening either contract.
 * @param e Non-`none` repository error to translate.
 * @param[out] error Destination; ignored when null. On return holds:
 * `slug_conflict` / "slug already in use" for `already_exists`;
 * `invalid_field` / "invalid link" for `invalid_argument`; `not_found`
 * / "Link not found" for `not_found`; `storage_failure` / "repository
 * failure" for every other value (including `transient_failure` and
 * `permanent_failure`).
 */
void map_repo_error(::RepoError e, AppError* error)
{
    if (error == nullptr) {
        return;
    }
    switch (e) {
        case ::RepoError::already_exists:
            *error =
                AppError {AppErrorCode::slug_conflict, "slug already in use"};
            return;
        case ::RepoError::invalid_argument:
            *error = AppError {AppErrorCode::invalid_field, "invalid link"};
            return;
        case ::RepoError::not_found:
            *error = AppError {AppErrorCode::not_found, "Link not found"};
            return;
        case ::RepoError::none:
        case ::RepoError::transient_failure:
        case ::RepoError::permanent_failure:
            break;
    }
    *error = AppError {AppErrorCode::storage_failure, "repository failure"};
}

/**
 * @brief Best-effort `Delete` on the configured cache-aside store.
 *
 * A no-op when `cache` is null. The `::ICacheStore::Delete` contract is
 * non-throwing, but a misbehaving adapter is still contained here: any
 * exception is swallowed so a cache failure can never fail the write
 * request (cache-aside contract, CLAUDE.md). The backend result is
 * intentionally ignored.
 * @param cache Configured cache-aside store, or null when none is
 * configured; not owned.
 * @param slug Short-code slug whose cached copy to evict.
 */
void best_effort_cache_delete(::ICacheStore* cache, const std::string& slug)
{
    if (cache == nullptr) {
        return;
    }
    try {
        ::CacheError cache_error = ::CacheError::none;
        (void)cache->Delete(slug, &cache_error);
    } catch (...) {
        // Cache failures never fail a request; nothing is logged because
        // the slug is already known to the caller and no value is exposed.
    }
}

}  // namespace

RepositoryLinkStore::RepositoryLinkStore(
    std::shared_ptr<::IMetadataRepository> repo,
    std::shared_ptr<::ICacheStore> cache,
    std::shared_ptr<url_shortener::ILinkCacheStore> l1,
    const IClock& clock,
    RepositoryLinkStoreOptions options)
    : m_repo_(std::move(repo))
    , m_cache_(std::move(cache))
    , m_l1_(std::move(l1))
    , m_clock_(clock)
    , m_options_(options)
{
    if (m_repo_ == nullptr) {
        throw std::invalid_argument(
            "RepositoryLinkStore: repo must not be null");
    }
    if (m_l1_ == nullptr) {
        throw std::invalid_argument("RepositoryLinkStore: l1 must not be null");
    }
    (void)m_clock_;
}

bool RepositoryLinkStore::create(const Link& link, AppError* error)
{
    // 1. Map to a create request through the codec (no re-validation of
    //    URL/slug happens here; that stays upstream, threat model T-40).
    ::CreateLinkRequest request;
    std::string codec_error;
    if (!link_to_create_request(link, &request, &codec_error)) {
        if (error != nullptr) {
            *error = AppError {AppErrorCode::internal, "invalid link record"};
        }
        return false;
    }

    // 2. The repositories store `now` as both created_at and updated_at;
    //    an unparseable created_at is a malformed record, not a backend
    //    failure, so fail before any repository call.
    const auto now = parseRfc3339Zulu(link.created_at);
    if (!now.has_value()) {
        if (error != nullptr) {
            *error = AppError {AppErrorCode::internal, "invalid link record"};
        }
        return false;
    }

    // 3. Persist + invalidate under the store write lock (outer lock in
    //    the m_write_mutex_ -> m_stats_mutex_ order), so this create cannot
    //    interleave with a concurrent update/flush_stats of the same slug.
    //    Uniqueness is still enforced atomically by the repository. The
    //    redirect fast path never takes this lock (C10).
    std::lock_guard<std::mutex> write_lock(m_write_mutex_);
    ::RepoError repo_error = ::RepoError::none;
    if (!m_repo_->CreateLink(request, link.id, *now, &repo_error)) {
        map_repo_error(repo_error, error);
        return false;
    }

    // 4. Populate L1 with a fresh copy so the creator's next read is a
    //    hit, and invalidate the configured cache best-effort.
    m_l1_->set(link.slug, link);
    best_effort_cache_delete(m_cache_.get(), link.slug);
    return true;
}

std::optional<Link> RepositoryLinkStore::findBySlug(
    const std::string& slug) const
{
    // 1. L1 hot-path cache: a hit is exactly one lookup, no repository
    //    I/O (redirect fast path, C10). The configured ::ICacheStore is
    //    never consulted for link data (threat model T-38).
    if (auto cached = m_l1_->get(slug)) {
        return cached;
    }

    // 2. Miss -> single authoritative repository read.
    ::RepoError repo_error = ::RepoError::none;
    std::optional<::LinkRecord> record =
        m_repo_->GetByShortCode(slug, &repo_error);

    if (!record.has_value()) {
        // An absent slug is not an error and is not cached (negative
        // results are never cached). A backend error is logged with the
        // error name only and also surfaces as nullopt (R-5 / T-35).
        if (repo_error != ::RepoError::none) {
            auto log = observability::LoggerFactory::Component(k_log_component);
            log.warn("link_store_read_failed",
                     {{"slug", slug}, {"error", repo_error_name(repo_error)}});
        }
        return std::nullopt;
    }

    // 3. Decode (fail-closed), merge any pending stat delta, and populate
    //    L1 on success. Merging before caching keeps "persisted + pending"
    //    the observed value, so an L1 expiry/eviction never regresses
    //    counts (subtask 05 merge-on-load).
    std::optional<Link> link = decode(*record, slug);
    if (link.has_value()) {
        merge_pending_stats(slug, &*link);
        m_l1_->set(slug, *link);
    }
    return link;
}

std::optional<Link> RepositoryLinkStore::findById(const std::string& id) const
{
    if (id.empty()) {
        return std::nullopt;
    }

    // Single indexed lookup: GetById returns inactive and soft-deleted
    // records too, so an admin lookup finds disabled/deleted links. The
    // former bounded ListLinks scan (threat model T-36) is gone.
    ::RepoError repo_error = ::RepoError::none;
    std::optional<::LinkRecord> record = m_repo_->GetById(id, &repo_error);

    if (!record.has_value()) {
        // An absent id is not an error and is not logged. A backend error
        // is logged with the id and error name only and also surfaces as
        // nullopt (R-5 / T-35).
        if (repo_error != ::RepoError::none) {
            auto log = observability::LoggerFactory::Component(k_log_component);
            log.warn("link_store_read_failed",
                     {{"id", id}, {"error", repo_error_name(repo_error)}});
        }
        return std::nullopt;
    }

    // Decode (fail-closed), merge any pending stat delta, and populate L1
    // on success (subtask 05 merge-on-load).
    std::optional<Link> link = decode(*record, record->short_code);
    if (link.has_value()) {
        merge_pending_stats(link->slug, &*link);
        m_l1_->set(link->slug, *link);
    }
    return link;
}

bool RepositoryLinkStore::slugExists(const std::string& slug) const
{
    ::RepoError repo_error = ::RepoError::none;
    const bool exists = m_repo_->Exists(slug, &repo_error);
    if (repo_error != ::RepoError::none) {
        auto log = observability::LoggerFactory::Component(k_log_component);
        log.warn("link_store_exists_failed",
                 {{"slug", slug}, {"error", repo_error_name(repo_error)}});
        return false;
    }
    return exists;
}

void RepositoryLinkStore::invalidateCache(const std::string& slug)
{
    m_l1_->erase(slug);
    // Best-effort invalidation of the configured cache-aside store through
    // the same helper as create/update: neither a failure nor a throwing
    // adapter ever fails a request (cache-aside contract).
    best_effort_cache_delete(m_cache_.get(), slug);
}

bool RepositoryLinkStore::update(const Link& link, AppError* error)
{
    // 1. Map to a full record through the codec (soft delete arrives
    //    here as a normal update with deleted_at set).
    ::LinkRecord record;
    std::string codec_error;
    if (!link_to_record(link, &record, &codec_error)) {
        if (error != nullptr) {
            *error = AppError {AppErrorCode::internal, "invalid link record"};
        }
        return false;
    }

    // 2. Persist + invalidate under the store write lock (outer lock in
    //    the m_write_mutex_ -> m_stats_mutex_ order), so the write and the
    //    both-tier invalidation cannot interleave with the flusher's
    //    read-modify-write of the same slug. This closes the in-process
    //    R-1 window: a concurrent flush can no longer revert this
    //    disable/soft-delete. The cross-process race remains accepted (D12).
    std::lock_guard<std::mutex> write_lock(m_write_mutex_);

    // Preserve the stored redirect statistics: a metadata update must never
    // change them. The counters are owned exclusively by recordRedirect and
    // the write-behind flusher; the `link` handed to update carries a view
    // whose stats may already include the not-yet-persisted overlay
    // (merge-on-load in findBySlug). Writing that merged value back while the
    // pending delta still exists would double-count it on the next read and
    // again on the next flush. Overwrite the record's stats attribute with
    // whatever the store currently holds (GetById returns the record in every
    // lifecycle state, including soft-deleted, so restore/update of a deleted
    // record keeps its counters), discarding the incoming stats, so an update
    // is a no-op for statistics. The flusher writes stats through the
    // repository directly (not this method), so it is unaffected.
    //
    // If the re-read finds NO record (F5 hardening): the link vanished between
    // the caller's read and this write, so there is nothing to preserve and the
    // overlay-merged stats carried by `link` must NOT be persisted (that would
    // both resurrect a deleted record's counters and double-count the still
    // pending delta on the next read). Invalidate the stale view and surface
    // the store's own result WITHOUT calling UpdateLink: no backend error means
    // a concurrent delete (the store's not_found); a backend error means a
    // transient failure (the storage failure).
    ::RepoError stats_read_error = ::RepoError::none;
    std::optional<::LinkRecord> current =
        m_repo_->GetById(link.id, &stats_read_error);
    if (!current.has_value()) {
        m_l1_->erase(link.slug);
        best_effort_cache_delete(m_cache_.get(), link.slug);
        if (stats_read_error != ::RepoError::none) {
            map_repo_error(stats_read_error, error);
        }
        else {
            map_repo_error(::RepoError::not_found, error);
        }
        return false;
    }

    Link::Stats stored;
    if (const auto existing = get_stats_attribute(current->attributes)) {
        stored = *existing;
    }
    set_stats_attribute(&record.attributes, stored);

    ::RepoError repo_error = ::RepoError::none;
    const bool ok = m_repo_->UpdateLink(record, &repo_error);

    // 3. Invalidate both tiers whether the write succeeded or failed: a
    //    failed write leaves an uncertain state (it may have committed
    //    before the error, e.g. a post-commit timeout), so the next read
    //    must reload and never serve a value older than this write. The
    //    shared cache matters most: entries for non-expiring links carry
    //    no TTL there, so a lost disable/delete would otherwise be served
    //    indefinitely.
    m_l1_->erase(link.slug);
    best_effort_cache_delete(m_cache_.get(), link.slug);
    if (!ok) {
        map_repo_error(repo_error, error);
        return false;
    }
    return true;
}

RepositoryLinkStore::~RepositoryLinkStore()
{
    stop_stats_flusher();
}

bool RepositoryLinkStore::recordRedirect(const Link& served, AppError* error)
{
    (void)error;  // best-effort: never surfaces a synchronous failure.
    const std::string& slug = served.slug;
    const auto now = m_clock_.now();

    // 1. Accumulate the delta under the stats lock (O(1), no I/O).
    {
        std::lock_guard<std::mutex> lock(m_stats_mutex_);
        StatsDelta& delta = m_pending_[slug];
        delta.redirects += 1;
        if (!delta.last_accessed_at.has_value()
            || *delta.last_accessed_at < now)
        {
            delta.last_accessed_at = now;
        }
    }

    // 2. Patch the L1 copy in place. MUST be patch, never set: set would
    //    refresh stored_at on every redirect, so a continuously hit link
    //    disabled/deleted by another process would never expire (T-32).
    //    patch is a no-op on an absent/expired entry (never resurrects).
    m_l1_->patch(slug,
                 [&now](Link& cached)
                 {
                     cached.stats.total_redirects += 1;
                     cached.stats.redirects_24h += 1;
                     cached.stats.redirects_7d += 1;
                     cached.stats.last_accessed_at = formatTimestamp(now);
                 });

    // 3. Write-through mode (in-memory backend, interval == 0): persist
    //    now from the caller's thread. On persistent backends this branch
    //    is never taken, so the request thread does no repository I/O.
    if (m_options_.stats_flush_interval.count() == 0) {
        flush_stats();
    }
    return true;
}

void RepositoryLinkStore::mergeLiveStats(std::vector<LinkView>& views) const
{
    // Snapshot only the deltas for this page's slugs under the stats lock, then
    // release the lock before applying them. The lock is thus held for O(page)
    // map lookups, never across the whole merge, so a concurrent recordRedirect
    // (which also takes m_stats_mutex_) is not blocked for the duration of a
    // large page. Reading m_pending_ exactly once means a delta is neither lost
    // nor double-applied: a redirect recorded after the snapshot simply lands
    // in m_pending_ and is reflected on the next mergeLiveStats call.
    std::unordered_map<std::string, StatsDelta> snapshot;
    {
        std::lock_guard<std::mutex> lock(m_stats_mutex_);
        if (m_pending_.empty()) {
            return;
        }
        for (const LinkView& view : views) {
            const auto it = m_pending_.find(view.slug);
            if (it != m_pending_.end()) {
                snapshot.emplace(view.slug, it->second);
            }
        }
    }
    if (snapshot.empty()) {
        return;
    }

    for (LinkView& view : views) {
        const auto it = snapshot.find(view.slug);
        if (it == snapshot.end()) {
            continue;
        }
        const StatsDelta& delta = it->second;
        view.stats.total_redirects += delta.redirects;
        view.stats.redirects_24h += delta.redirects;
        view.stats.redirects_7d += delta.redirects;
        if (delta.last_accessed_at.has_value()) {
            view.stats.last_accessed_at =
                formatTimestamp(*delta.last_accessed_at);
        }
    }
}

void RepositoryLinkStore::readPageWithLiveStats(
    const std::function<void()>& read_page, std::vector<LinkView>& views) const
{
    // Only management-page reads take this lock; redirect requests do not
    // acquire it and cannot be delayed by a repository flush.
    std::lock_guard<std::mutex> flush_lock(m_flush_mutex_);
    read_page();
    mergeLiveStats(views);
}

void RepositoryLinkStore::merge_pending_stats(const std::string& slug,
                                              Link* link) const
{
    std::lock_guard<std::mutex> lock(m_stats_mutex_);
    const auto pending = m_pending_.find(slug);
    if (pending != m_pending_.end()) {
        link->stats.total_redirects += pending->second.redirects;
        link->stats.redirects_24h += pending->second.redirects;
        link->stats.redirects_7d += pending->second.redirects;
    }
    if (pending != m_pending_.end()
        && pending->second.last_accessed_at.has_value())
    {
        link->stats.last_accessed_at =
            formatTimestamp(*pending->second.last_accessed_at);
    }
}

void RepositoryLinkStore::requeue_delta(const std::string& slug,
                                        const StatsDelta& delta)
{
    std::lock_guard<std::mutex> lock(m_stats_mutex_);
    StatsDelta& current = m_pending_[slug];
    current.redirects += delta.redirects;
    if (delta.last_accessed_at.has_value()
        && (!current.last_accessed_at.has_value()
            || *current.last_accessed_at < *delta.last_accessed_at))
    {
        current.last_accessed_at = delta.last_accessed_at;
    }
}

void RepositoryLinkStore::flush_stats()
{
    // Periodic / explicit flush: process every pending slug (no deadline).
    drain_pending(std::nullopt);
}

void RepositoryLinkStore::drain_pending(
    std::optional<std::chrono::steady_clock::time_point> deadline)
{
    // Keep a page read and its live overlay on one side of the persistence
    // transition. The redirect path never takes this management/read lock.
    std::lock_guard<std::mutex> flush_lock(m_flush_mutex_);

    // 1. Swap pending out under the stats lock; new deltas accumulate in a
    //    fresh map while we persist, and the lock is never held across I/O.
    std::unordered_map<std::string, StatsDelta> pending;
    {
        std::lock_guard<std::mutex> lock(m_stats_mutex_);
        pending.swap(m_pending_);
    }
    if (pending.empty()) {
        return;
    }

    // Coalesced failure/drop accounting: at most one warn line per cycle.
    int failures = 0;
    ::RepoError last_error = ::RepoError::none;
    int dropped = 0;

    auto entry = pending.begin();
    for (; entry != pending.end(); ++entry) {
        // Time-box the shutdown flush: once the budget is spent, stop and
        // drop the remaining deltas (best-effort stats, D12).
        if (deadline.has_value()
            && std::chrono::steady_clock::now() >= *deadline)
        {
            break;
        }

        const std::string& slug = entry->first;
        const StatsDelta& delta = entry->second;

        // 2. Per-slug read-modify-write under the store write lock (taken
        //    and released per slug, so a long flush never blocks writers).
        //    Holding it across the GetByShortCode -> patch lnk_stats ->
        //    UpdateLink serializes the flush with create/update and closes
        //    the in-process R-1 window. The whole body is guarded so a
        //    throwing repository (or bad_alloc) re-queues the delta instead
        //    of propagating out of the flusher thread / destructor.
        std::lock_guard<std::mutex> write_lock(m_write_mutex_);
        try {
            ::RepoError repo_error = ::RepoError::none;
            std::optional<::LinkRecord> fresh =
                m_repo_->GetByShortCode(slug, &repo_error);
            if (!fresh.has_value()) {
                if (repo_error != ::RepoError::none) {
                    // Backend error, not a confirmed deletion: keep it.
                    requeue_delta(slug, delta);
                    ++failures;
                    last_error = repo_error;
                }
                // Absent with no error: deleted upstream, drop the delta.
                continue;
            }

            // 3. Narrow read-modify-write of only the lnk_stats attribute
            //    on the fresh record, so enabled/deleted_at/tags that
            //    changed since the redirect read cannot be reverted.
            Link::Stats stats;
            if (auto existing = get_stats_attribute(fresh->attributes)) {
                stats = *existing;
            }
            stats.total_redirects += delta.redirects;
            stats.redirects_24h += delta.redirects;
            stats.redirects_7d += delta.redirects;
            if (delta.last_accessed_at.has_value()) {
                stats.last_accessed_at =
                    formatTimestamp(*delta.last_accessed_at);
            }
            set_stats_attribute(&fresh->attributes, stats);

            ::RepoError update_error = ::RepoError::none;
            if (!m_repo_->UpdateLink(*fresh, &update_error)) {
                // Re-queue (no loss, no double count) and continue.
                requeue_delta(slug, delta);
                ++failures;
                last_error = update_error;
            }
        } catch (...) {
            // Non-conforming repository or bad_alloc: keep the delta so the
            // next cycle can retry, and never propagate.
            requeue_delta(slug, delta);
            ++failures;
        }
    }

    // Any slug not reached before the deadline is dropped (best-effort).
    for (; entry != pending.end(); ++entry) {
        ++dropped;
    }

    // 4. Coalesced logging: one line per cycle, no slug list, no values.
    if (failures > 0) {
        auto log = observability::LoggerFactory::Component(k_log_component);
        log.warn("link_store_stats_flush_failed",
                 {{"failures", std::to_string(failures)},
                  {"error", repo_error_name(last_error)}});
    }
    if (dropped > 0) {
        auto log = observability::LoggerFactory::Component(k_log_component);
        log.warn("link_store_stats_flush_dropped",
                 {{"dropped", std::to_string(dropped)}});
    }
}

void RepositoryLinkStore::flusher_loop()
{
    std::unique_lock<std::mutex> lock(m_flusher_mutex_);
    while (!m_flusher_stop_) {
        // Wait out the interval; wake early only on stop. A timeout (the
        // predicate is still false) means "time to flush".
        m_flusher_cv_.wait_for(lock,
                               m_options_.stats_flush_interval,
                               [this] { return m_flusher_stop_; });
        if (m_flusher_stop_) {
            break;
        }
        // Release the flusher lock across the (potentially slow) flush so
        // stop_stats_flusher can still signal promptly. Guard the flush so
        // a throwing repository cannot escape and std::terminate the
        // process; pending deltas are preserved by drain_pending's per-slug
        // guard and retried on the next interval.
        lock.unlock();
        try {
            flush_stats();
        } catch (...) {
            // Swallowed: the flusher thread must survive any flush failure.
        }
        lock.lock();
    }
}

void RepositoryLinkStore::start_stats_flusher()
{
    // Write-through mode needs no thread.
    if (m_options_.stats_flush_interval.count() == 0) {
        return;
    }
    if (m_flusher_thread_.joinable()) {
        return;  // already running
    }
    {
        std::lock_guard<std::mutex> lock(m_flusher_mutex_);
        m_flusher_stop_ = false;
    }
    m_flusher_thread_ = std::thread([this] { flusher_loop(); });
}

void RepositoryLinkStore::stop_stats_flusher()
{
    if (m_flusher_thread_.joinable()) {
        {
            std::lock_guard<std::mutex> lock(m_flusher_mutex_);
            m_flusher_stop_ = true;
        }
        m_flusher_cv_.notify_all();
        m_flusher_thread_.join();
    }
    // Final, time-boxed drain so a delta accumulated since the last tick is
    // not lost, without letting teardown block unboundedly on slow backend
    // I/O: persist pending slugs until shutdown_flush_budget (measured on a
    // steady clock, never the injected IClock) elapses, then drop the rest.
    // Wrapped in catch(...) so this never throws from the (noexcept)
    // destructor. Runs even when the flusher was never started (tests,
    // write-through).
    try {
        const auto deadline =
            std::chrono::steady_clock::now() + m_options_.shutdown_flush_budget;
        drain_pending(deadline);
    } catch (...) {
        // Teardown must never throw; a failed final flush drops its
        // best-effort deltas.
    }
}

}  // namespace app
}  // namespace url_shortener
