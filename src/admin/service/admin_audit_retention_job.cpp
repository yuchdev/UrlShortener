#include "url_shortener/admin/service/admin_audit_retention_job.hpp"

#include <chrono>
#include <string>
#include <utility>
#include <vector>

#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/i_admin_audit_repository.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

///< Seconds in a day, for the `now - retention_days * 86400` cutoff.
constexpr std::int64_t k_seconds_per_day = 86400;

///< System-clock fallback when no clock is injected: current epoch seconds.
std::int64_t system_now_epoch()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

AdminAuditRetentionJob::AdminAuditRetentionJob(
    storage::IAdminAuditRepository& admin_trail,
    AuthAuditLogRepository& auth_trail,
    PersistentAuditSink& summary_sink,
    int retention_days,
    std::size_t batch_limit,
    Clock now,
    observability::Logger logger)
    : admin_trail_(admin_trail)
    , auth_trail_(auth_trail)
    , summary_sink_(summary_sink)
    , retention_days_(retention_days)
    , batch_limit_(batch_limit == 0 ? 1 : batch_limit)
    , now_(now ? std::move(now) : Clock(&system_now_epoch))
    , logger_(std::move(logger))
{
}

AdminAuditRetentionJob::~AdminAuditRetentionJob()
{
    stop();
}

bool AdminAuditRetentionJob::drainTrail(
    const std::function<bool(std::int64_t, std::size_t, std::size_t*,
                             std::string*)>& deleter,
    std::int64_t cutoff,
    std::size_t* total) noexcept
{
    *total = 0;
    // Loop bounded batches until a pass removes fewer than the batch size (the
    // backlog is drained) or a batch fails. Each batch is small so the single
    // SQLite writer is never held long.
    while (true) {
        std::size_t removed = 0;
        std::string error;
        if (!deleter(cutoff, batch_limit_, &removed, &error)) {
            // Value-free failure marker; never fatal, never blocks requests.
            logger_.error("admin_audit_retention_delete_failed", {});
            return false;
        }
        *total += removed;
        if (removed < batch_limit_) {
            return true;
        }
    }
}

void AdminAuditRetentionJob::emitSummary(const char* trail_name,
                                         std::size_t deleted,
                                         std::int64_t cutoff) noexcept
{
    storage::AdminAuditRecord row;
    row.occurred_at = now_();
    // Diagnostic, non-attacker principal label for the retention actor.
    row.console_user = "system";
    row.transport = "admin";
    row.action = "admin.audit_retention";
    row.result = "ok";
    // Count-only metadata (never per-row data), built with the sanctioned JSON
    // helpers so a value can never break the object (C6).
    const std::vector<std::pair<std::string, std::string>> fields = {
        {"trail", trail_name},
        {"deleted", std::to_string(deleted)},
        {"cutoff", std::to_string(cutoff)}};
    row.metadata_json = PersistentAuditSink::buildMetadataJson(fields);
    // Best-effort: a failed summary append is logged + counted by the sink and
    // never blocks requests.
    summary_sink_.recordTransportEvent(row);
}

AdminAuditRetentionResult AdminAuditRetentionJob::Run() noexcept
{
    AdminAuditRetentionResult result;
    if (retention_days_ <= 0) {
        // Defensively disabled: never a "delete everything" or future cutoff.
        result.enabled = false;
        return result;
    }
    result.enabled = true;
    const std::int64_t cutoff =
        now_() - static_cast<std::int64_t>(retention_days_) * k_seconds_per_day;
    result.cutoff_epoch_s = cutoff;

    // admin_audit_log trail (own SqlAdminAuditRepository connection, mutex-
    // serialized with appends).
    storage::IAdminAuditRepository* admin_trail = &admin_trail_;
    result.admin_error = !drainTrail(
        [admin_trail](std::int64_t c, std::size_t n, std::size_t* d,
                      std::string* e)
        { return admin_trail->deleteOlderThan(c, n, d, e); },
        cutoff, &result.admin_deleted);

    // auth_audit_log trail (retention-dedicated session).
    AuthAuditLogRepository* auth_trail = &auth_trail_;
    result.auth_error = !drainTrail(
        [auth_trail](std::int64_t c, std::size_t n, std::size_t* d,
                     std::string* e)
        { return auth_trail->deleteOlderThan(c, n, d, e); },
        cutoff, &result.auth_deleted);

    // One summary row per trail, ONLY when that trail actually deleted rows, so
    // an idle system never grows the trail.
    if (result.admin_deleted > 0) {
        emitSummary("admin_audit_log", result.admin_deleted, cutoff);
    }
    if (result.auth_deleted > 0) {
        emitSummary("auth_audit_log", result.auth_deleted, cutoff);
    }
    return result;
}

void AdminAuditRetentionJob::start(std::chrono::seconds period)
{
    if (period <= std::chrono::seconds(0)) {
        period = std::chrono::seconds(1);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = false;
    }
    thread_ = std::thread(
        [this, period]
        {
            std::unique_lock<std::mutex> lock(mutex_);
            while (!stop_) {
                // Wait the period, waking early on stop. Returns true only when
                // stop was requested, so we never run a pass after stop.
                if (cv_.wait_for(lock, period, [this] { return stop_; })) {
                    break;
                }
                lock.unlock();
                Run();  // noexcept
                lock.lock();
            }
        });
}

void AdminAuditRetentionJob::stop() noexcept
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

}  // namespace admin
}  // namespace url_shortener
