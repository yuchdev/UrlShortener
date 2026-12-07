#include "url_shortener/admin/service/persistent_audit_sink.hpp"

#include <chrono>
#include <exception>

#include "url_shortener/core/utils.hpp"
#include "url_shortener/storage/admin_audit_sanitize.hpp"

namespace url_shortener::admin
{

namespace
{

/**
 * @brief Current epoch seconds from the system clock.
 * @return Seconds since the Unix epoch.
 */
std::int64_t system_now_epoch()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

std::string boundedAuditDedupKey(const std::string& event,
                                 const std::string& peer_hash,
                                 const std::string& peer_raw,
                                 const std::string& reason,
                                 const std::string& subject)
{
    std::string key = event;
    key += ":";
    key += peer_hash.empty() ? peer_raw : peer_hash;
    // The subject is inserted BEFORE the reason and only when non-empty, so a
    // subject-less event keeps the exact historical `event:peer[:reason]` key
    // shape (D2). Because the subject is always a `:`-free token (a canonical
    // username or a fixed target-type word) and the reason is a fixed code, the
    // 4-segment authenticated key can never collide with a 3-segment anonymous
    // key.
    if (!subject.empty()) {
        key += ":";
        key += subject;
    }
    if (!reason.empty()) {
        key += ":";
        key += reason;
    }
    return key;
}

std::string sessionReadAuditDedupKey(const std::string& event,
                                     const std::string& session_id,
                                     const std::string& subject,
                                     const std::string& action)
{
    // The session id is the key's identity slot (the `peer_raw` position, with no
    // peer hash); the subject (target type) is inserted before the action so a
    // `visitor.get` and an `ip.get` from the same session do not collide (D2).
    return boundedAuditDedupKey(event, std::string(), session_id, action,
                                subject);
}

PersistentAuditSink::PersistentAuditSink(
    storage::IAdminAuditRepository& repository,
    observability::Logger logger,
    std::function<std::int64_t()> now)
    : repository_(repository)
    , logger_(std::move(logger))
    , now_(now ? std::move(now) : std::function<std::int64_t()>(system_now_epoch))
{
}

std::string PersistentAuditSink::buildMetadataJson(
    const std::vector<std::pair<std::string, std::string>>& fields)
{
    // Built only with the sanctioned core/utils.hpp JSON encoder: jsonString
    // escapes and quotes each key/value, and stripControlBytes removes any
    // control byte first so neither a row nor a log line can be forged (T-144).
    std::string out = "{";
    bool first = true;
    for (const auto& field : fields) {
        if (!first) {
            out += ",";
        }
        first = false;
        out += jsonString(storage::stripControlBytes(field.first));
        out += ":";
        out += jsonString(storage::stripControlBytes(field.second));
    }
    out += "}";
    return out;
}

bool PersistentAuditSink::appendRow(
    const storage::AdminAuditRecord& record) noexcept
{
    try {
        std::string error;
        if (!repository_.append(record, &error)) {
            failures_.fetch_add(1, std::memory_order_relaxed);
            // Never silent (T-144): the stable marker lets operators alert on a
            // dropped audit row; the echoed fields are control-byte-stripped so
            // a hostile action/target cannot forge a log line (CWE-117).
            logger_.error(
                "admin_audit_write_failed",
                {{"action", storage::stripControlBytes(record.action)},
                 {"error", storage::stripControlBytes(error)}});
            return false;
        }
        return true;
    }
    catch (const std::exception& ex) {
        failures_.fetch_add(1, std::memory_order_relaxed);
        try {
            logger_.error("admin_audit_write_failed",
                          {{"action", storage::stripControlBytes(record.action)},
                           {"error", storage::stripControlBytes(ex.what())}});
        }
        catch (...) {
            // Logging itself failed; the counter already recorded the drop.
        }
        return false;
    }
    catch (...) {
        failures_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
}

void PersistentAuditSink::record(const commands::AuditRecord& record) noexcept
{
    storage::AdminAuditRecord row;
    // Map the command audit line; command rows carry null source_ip_hash /
    // request_id / target_type (the command layer carries none). metadata_json
    // records only the supplied argument NAMES (never values, C6): the registry
    // already sorted, de-duplicated and capped them, and here they are rendered
    // as `{"fields":[...]}` with the sanctioned JSON encoder (jsonString escapes
    // each name); sanitizeAuditRecord later caps the column to the metadata cap.
    row.occurred_at = now_ ? now_() : system_now_epoch();
    row.console_user = record.principal;
    row.transport = record.transport;
    row.action = record.command;
    row.target_id = record.target;
    row.result = record.outcome;
    row.metadata_json =
        "{\"fields\":" + commands::audit_field_names_json(record.fields) + "}";
    appendRow(row);
}

bool PersistentAuditSink::recordTransportEvent(
    const storage::AdminAuditRecord& record) noexcept
{
    return appendRow(record);
}

void PersistentAuditSink::recordTransportEventBounded(
    const storage::AdminAuditRecord& record,
    const std::string& dedup_key,
    std::int64_t window_seconds) noexcept
{
    const std::int64_t window = window_seconds > 0 ? window_seconds : 1;
    const std::int64_t bucket = record.occurred_at / window;
    {
        std::lock_guard<std::mutex> lock(dedup_mutex_);
        // Bound the map so it is not a memory-DoS vector itself: a flood from
        // many distinct peers would grow it, so drop the whole map past a cap
        // (worst case re-emits one row per key after a reset - still bounded).
        constexpr std::size_t k_dedup_cap = 4096;
        if (dedup_.size() > k_dedup_cap) {
            dedup_.clear();
        }
        auto it = dedup_.find(dedup_key);
        if (it != dedup_.end() && it->second == bucket) {
            return;  // already emitted for this key in this window
        }
        dedup_[dedup_key] = bucket;
    }
    appendRow(record);
}

std::uint64_t PersistentAuditSink::failure_count() const noexcept
{
    return failures_.load(std::memory_order_relaxed);
}

}  // namespace url_shortener::admin
