#include <algorithm>
#include <chrono>
#include <string>
#include <utility>
#include <vector>

#include "url_shortener/admin/service/identity_retention_job.hpp"

#include <soci/postgresql/soci-postgresql.h>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"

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

/**
 * @brief Backend heuristic shared with the SQL repositories.
 * @param dsn Connection string.
 * @return `true` when @p dsn denotes PostgreSQL.
 */
bool is_postgres_dsn(const std::string& dsn)
{
    return dsn.rfind("postgresql://", 0) == 0
        || dsn.rfind("postgres://", 0) == 0
        || dsn.find("host=") != std::string::npos
        || dsn.find("dbname=") != std::string::npos;
}

}  // namespace

IdentityRetentionJob::IdentityRetentionJob(const std::string& dsn,
                                           PersistentAuditSink& summary_sink,
                                           int retention_days,
                                           std::size_t batch_limit,
                                           Clock now,
                                           observability::Logger logger)
    : summary_sink_(summary_sink)
    , retention_days_(retention_days)
    , batch_limit_(batch_limit == 0 ? 1 : batch_limit)
    , now_(now ? std::move(now) : Clock(&system_now_epoch))
    , logger_(std::move(logger))
{
    is_postgres_ = is_postgres_dsn(dsn);
    if (is_postgres_) {
        session_.open(soci::postgresql, dsn);
    }
    else {
        session_.open(soci::sqlite3, dsn);
        session_ << "PRAGMA busy_timeout = 5000;";
    }
}

IdentityRetentionJob::~IdentityRetentionJob()
{
    stop();
}

bool IdentityRetentionJob::drainTable(const char* table,
                                      const char* age_column,
                                      std::int64_t cutoff,
                                      std::size_t* total) noexcept
{
    *total = 0;
    // The table/age-column are fixed literals chosen by this job (never client
    // text); the cutoff and batch limit are bound. Portable bounded delete
    // (neither SQLite nor PostgreSQL supports DELETE ... LIMIT): delete exactly
    // the oldest N ids under the cutoff.
    const std::string sql = std::string("DELETE FROM ") + table
        + " WHERE id IN (SELECT id FROM " + table + " WHERE " + age_column
        + " < :cutoff ORDER BY " + age_column + " ASC LIMIT :limit)";
    const int limit = static_cast<int>(
        std::min<std::size_t>(batch_limit_, static_cast<std::size_t>(1) << 30));
    while (true) {
        try {
            std::lock_guard<std::mutex> lock(session_mutex_);
            soci::statement st = (session_.prepare << sql,
                                  soci::use(cutoff, "cutoff"),
                                  soci::use(limit, "limit"));
            st.execute(true);
            const long long affected = st.get_affected_rows();
            const std::size_t removed =
                static_cast<std::size_t>(affected < 0 ? 0 : affected);
            *total += removed;
            if (removed < batch_limit_) {
                return true;
            }
        } catch (const std::exception&) {
            logger_.error("identity_retention_delete_failed", {});
            return false;
        }
    }
}

void IdentityRetentionJob::emitSummary(
    const IdentityRetentionResult& result) noexcept
{
    storage::AdminAuditRecord row;
    row.occurred_at = now_();
    row.console_user = "system";
    row.transport = "admin";
    row.action = "admin.identity_retention";
    row.result = "ok";
    const std::vector<std::pair<std::string, std::string>> fields = {
        {"tracking_event", std::to_string(result.tracking_deleted)},
        {"fingerprint_signal", std::to_string(result.signal_deleted)},
        {"fingerprint_regeneration_event",
         std::to_string(result.regeneration_deleted)},
        {"cutoff", std::to_string(result.cutoff_epoch_s)}};
    row.metadata_json = PersistentAuditSink::buildMetadataJson(fields);
    summary_sink_.recordTransportEvent(row);
}

IdentityRetentionResult IdentityRetentionJob::Run() noexcept
{
    IdentityRetentionResult result;
    if (retention_days_ <= 0) {
        result.enabled = false;
        return result;
    }
    result.enabled = true;
    const std::int64_t cutoff =
        now_() - static_cast<std::int64_t>(retention_days_) * k_seconds_per_day;
    result.cutoff_epoch_s = cutoff;

    const bool tracking_ok = drainTable(
        "tracking_event", "occurred_at", cutoff, &result.tracking_deleted);
    const bool signal_ok = drainTable(
        "fingerprint_signal", "created_at", cutoff, &result.signal_deleted);
    const bool regen_ok = drainTable("fingerprint_regeneration_event",
                                     "occurred_at",
                                     cutoff,
                                     &result.regeneration_deleted);
    result.error = !(tracking_ok && signal_ok && regen_ok);

    // One summary row per pass, only when something was deleted (an idle system
    // never grows the trail).
    if (result.tracking_deleted > 0 || result.signal_deleted > 0
        || result.regeneration_deleted > 0)
    {
        emitSummary(result);
    }
    return result;
}

void IdentityRetentionJob::start(std::chrono::seconds period)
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
                if (cv_.wait_for(lock, period, [this] { return stop_; })) {
                    break;
                }
                lock.unlock();
                Run();  // noexcept
                lock.lock();
            }
        });
}

void IdentityRetentionJob::stop() noexcept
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
