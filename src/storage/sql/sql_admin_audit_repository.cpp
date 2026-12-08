#include <algorithm>
#include <cstdint>
#include <string>

#include "url_shortener/storage/sql/sql_admin_audit_repository.hpp"

#include <openssl/rand.h>
#include <soci/postgresql/soci-postgresql.h>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/storage/admin_audit_sanitize.hpp"

namespace url_shortener::storage::sql
{

namespace
{

/**
 * @brief Backend heuristic shared with the other SQL repositories.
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

/**
 * @brief Generates a 32-hex-character random opaque audit row id.
 *
 * Strategy on CSPRNG failure: return an **empty** string rather than a
 * predictable or fixed value. @ref SqlAdminAuditRepository::append treats an
 * empty generated id as a hard failure and returns `false` via the
 * `bool` + `*error` convention (the sink already counts and logs failed
 * appends), so a weak-entropy environment loses the row loudly instead of
 * silently writing collision-prone or guessable ids.
 *
 * @return A lower-case 32-hex string on success; an empty string when
 * `RAND_bytes` reports failure.
 */
std::string random_id()
{
    unsigned char bytes[16];
    static const char* const kHex = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    if (RAND_bytes(bytes, static_cast<int>(sizeof(bytes))) == 1) {
        for (unsigned char byte : bytes) {
            out.push_back(kHex[byte >> 4]);
            out.push_back(kHex[byte & 0x0F]);
        }
    }
    return out;
}

/**
 * @brief Expands an optional string into a value + SOCI indicator pair.
 * @param opt The optional source value.
 * @param value Receives the value (or empty when disengaged).
 * @param ind Receives `soci::i_ok` when engaged, else `soci::i_null`.
 */
void to_indicator(const std::optional<std::string>& opt,
                  std::string& value,
                  soci::indicator& ind)
{
    if (opt.has_value()) {
        value = *opt;
        ind = soci::i_ok;
    }
    else {
        value.clear();
        ind = soci::i_null;
    }
}

///< The fixed, fully-parametrized filter predicate shared by the count and page
///< queries. Each `*_set` integer flag (0/1) toggles its filter, so the bind
///< list is a fixed shape regardless of which filters the caller set - no user
///< text is ever concatenated into SQL.
constexpr const char* kFilterPredicate =
    " WHERE (:from_set = 0 OR occurred_at >= :from_val)"
    " AND (:to_set = 0 OR occurred_at <= :to_val)"
    " AND (:user_set = 0 OR console_user = :user_val)"
    " AND (:action_set = 0 OR action = :action_val)"
    " AND (:result_set = 0 OR result = :result_val)"
    " AND (:ttype_set = 0 OR target_type = :ttype_val)"
    " AND (:tid_set = 0 OR target_id = :tid_val)";

/**
 * @brief Reads one audit row from a dynamic SOCI row.
 * @param r The materialized row with the `admin_audit_log` columns.
 * @return The reconstructed record.
 */
AdminAuditRecord row_from_soci(const soci::row& r)
{
    AdminAuditRecord rec;
    rec.id = r.get<std::string>("id");
    rec.occurred_at = r.get<long long>("occurred_at");
    rec.console_user = r.get<std::string>("console_user");
    rec.transport = r.get<std::string>("transport");
    rec.action = r.get<std::string>("action");
    rec.result = r.get<std::string>("result");
    rec.target_id = r.get<std::string>("target_id");
    if (r.get_indicator("target_type") != soci::i_null) {
        rec.target_type = r.get<std::string>("target_type");
    }
    if (r.get_indicator("source_ip_hash") != soci::i_null) {
        rec.source_ip_hash = r.get<std::string>("source_ip_hash");
    }
    if (r.get_indicator("request_id") != soci::i_null) {
        rec.request_id = r.get<std::string>("request_id");
    }
    if (r.get_indicator("metadata_json") != soci::i_null) {
        rec.metadata_json = r.get<std::string>("metadata_json");
    }
    return rec;
}

}  // namespace

SqlAdminAuditRepository::SqlAdminAuditRepository(const std::string& dsn)
{
    is_postgres_ = is_postgres_dsn(dsn);
    if (is_postgres_) {
        session_.open(soci::postgresql, dsn);
    }
    else {
        session_.open(soci::sqlite3, dsn);
        // A second connection to the admin SQLite file (the auth store holds
        // the first); wait on a transient writer lock rather than failing fast.
        session_ << "PRAGMA busy_timeout = 5000;";
    }
    Bootstrap(is_postgres_);
}

void SqlAdminAuditRepository::Bootstrap(bool is_postgres)
{
    const char* ts_type = is_postgres ? "BIGINT" : "INTEGER";
    // `seq` is a per-table monotonic insertion counter used only as the stable
    // newest-first tie-break for rows that share one `occurred_at` second
    // (audit.list is specified newest-first; the opaque random `id` is not an
    // insertion order). It is populated by the INSERT below, never by a caller,
    // and is not projected back into AdminAuditRecord.
    session_ << std::string(
                    "CREATE TABLE IF NOT EXISTS admin_audit_log ("
                    "id TEXT PRIMARY KEY,"
                    "occurred_at ")
            + ts_type
            + " NOT NULL,"
              "console_user TEXT NOT NULL,"
              "transport TEXT NOT NULL,"
              "action TEXT NOT NULL,"
              "target_type TEXT,"
              "target_id TEXT NOT NULL,"
              "source_ip_hash TEXT,"
              "result TEXT NOT NULL,"
              "request_id TEXT,"
              "metadata_json TEXT,"
              "seq "
            + ts_type
            + " NOT NULL DEFAULT 0"
              ");";

    // Additively add `seq` to a table created before this change, idempotently
    // and without disturbing existing rows (they keep seq = 0 and fall back to
    // the `id DESC` final tie-break). Postgres has `IF NOT EXISTS`; SQLite does
    // not, so a duplicate-column failure on an already-migrated table is
    // expected and swallowed.
    if (is_postgres) {
        session_ << "ALTER TABLE admin_audit_log "
                    "ADD COLUMN IF NOT EXISTS seq BIGINT NOT NULL DEFAULT 0;";
    }
    else {
        try {
            session_ << "ALTER TABLE admin_audit_log "
                        "ADD COLUMN seq INTEGER NOT NULL DEFAULT 0;";
        } catch (const std::exception&) {
            // Column already present (fresh table or already migrated).
        }
    }

    session_ << "CREATE INDEX IF NOT EXISTS idx_admin_audit_occurred_at "
                "ON admin_audit_log(occurred_at);";
    session_ << "CREATE INDEX IF NOT EXISTS idx_admin_audit_occurred_seq "
                "ON admin_audit_log(occurred_at, seq);";
    // Dedicated single-column index on `seq` so the per-append
    // `MAX(seq)` is index-backed (O(log n)), not an unindexed full-table
    // scan, under the new tracking-driven write pressure on the shared
    // admin_auth.db (Task 06.0 subtask 06 chore; D5 / T-207). Additive,
    // idempotent, no behaviour change — only append cost.
    session_ << "CREATE INDEX IF NOT EXISTS idx_admin_audit_seq "
                "ON admin_audit_log(seq);";
    session_ << "CREATE INDEX IF NOT EXISTS idx_admin_audit_console_user "
                "ON admin_audit_log(console_user);";
    session_ << "CREATE INDEX IF NOT EXISTS idx_admin_audit_action "
                "ON admin_audit_log(action);";
}

bool SqlAdminAuditRepository::append(const AdminAuditRecord& record,
                                     std::string* error)
{
    std::lock_guard<std::mutex> lock(mutex_);
    AdminAuditRecord row = sanitizeAuditRecord(record);
    if (row.id.empty()) {
        row.id = random_id();
        if (row.id.empty()) {
            // CSPRNG failure: fail the append (never write an empty/guessable
            // PK). The caller/sink counts and logs this as a dropped audit row.
            if (error != nullptr) {
                *error = "failed to generate audit id: CSPRNG unavailable";
            }
            return false;
        }
    }

    std::string id = row.id;
    long long occurred_at = static_cast<long long>(row.occurred_at);
    std::string console_user = row.console_user;
    std::string transport = row.transport;
    std::string action = row.action;
    std::string target_id = row.target_id;
    std::string result = row.result;

    std::string target_type_val;
    soci::indicator target_type_ind = soci::i_null;
    to_indicator(row.target_type, target_type_val, target_type_ind);
    std::string source_ip_hash_val;
    soci::indicator source_ip_hash_ind = soci::i_null;
    to_indicator(row.source_ip_hash, source_ip_hash_val, source_ip_hash_ind);
    std::string request_id_val;
    soci::indicator request_id_ind = soci::i_null;
    to_indicator(row.request_id, request_id_val, request_id_ind);
    std::string metadata_json_val;
    soci::indicator metadata_json_ind = soci::i_null;
    to_indicator(row.metadata_json, metadata_json_val, metadata_json_ind);

    try {
        // `seq` is assigned MAX(seq)+1 atomically within the mutex-guarded
        // single connection, giving a monotonic insertion order that is the
        // stable newest-first tie-break for rows sharing one `occurred_at`. The
        // scalar subquery over the same table is portable to SQLite and
        // PostgreSQL (both read the pre-insert snapshot).
        session_ << "INSERT INTO admin_audit_log (id, occurred_at, "
                    "console_user, transport, action, target_type, target_id, "
                    "source_ip_hash, result, request_id, metadata_json, seq) "
                    "VALUES "
                    "(:id, :occurred_at, :console_user, :transport, :action, "
                    ":target_type, :target_id, :source_ip_hash, :result, "
                    ":request_id, :metadata_json, "
                    "(SELECT COALESCE(MAX(seq), 0) + 1 FROM admin_audit_log))",
            soci::use(id, "id"), soci::use(occurred_at, "occurred_at"),
            soci::use(console_user, "console_user"),
            soci::use(transport, "transport"), soci::use(action, "action"),
            soci::use(target_type_val, target_type_ind, "target_type"),
            soci::use(target_id, "target_id"),
            soci::use(source_ip_hash_val, source_ip_hash_ind, "source_ip_hash"),
            soci::use(result, "result"),
            soci::use(request_id_val, request_id_ind, "request_id"),
            soci::use(metadata_json_val, metadata_json_ind, "metadata_json");
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlAdminAuditRepository::query(const AdminAuditQuery& q,
                                    AdminAuditPage* out,
                                    std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }

    // Materialize every filter as a (set-flag, value) pair so the bind list is
    // a fixed shape; a disengaged optional binds flag=0 and a dummy value.
    int from_set = q.from ? 1 : 0;
    long long from_val = q.from ? static_cast<long long>(*q.from) : 0;
    int to_set = q.to ? 1 : 0;
    long long to_val = q.to ? static_cast<long long>(*q.to) : 0;
    int user_set = q.user ? 1 : 0;
    std::string user_val = q.user.value_or(std::string());
    int action_set = q.action ? 1 : 0;
    std::string action_val = q.action.value_or(std::string());
    int result_set = q.result ? 1 : 0;
    std::string result_val = q.result.value_or(std::string());
    int ttype_set = q.target_type ? 1 : 0;
    std::string ttype_val = q.target_type.value_or(std::string());
    int tid_set = q.target_id ? 1 : 0;
    std::string tid_val = q.target_id.value_or(std::string());

    // Clamp paging: an unbounded or over-large window is capped (defense in
    // depth; the arg layer bounds it upstream).
    constexpr std::size_t kMaxPage = 1000;
    // The upstream arg layer bounds the offset to a 1,000,000 budget; clamp to
    // that here (plus one, so an at-the-cap offset still yields an empty page)
    // instead of `1 << 31`, which overflows the `int` bind variable (UB).
    constexpr std::size_t kMaxOffset = 1000001;
    int limit = static_cast<int>(
        q.limit == 0 ? kMaxPage : std::min<std::size_t>(q.limit, kMaxPage));
    int offset = static_cast<int>(std::min<std::size_t>(q.offset, kMaxOffset));

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        long long total = 0;
        session_ << std::string("SELECT COUNT(*) FROM admin_audit_log")
                + kFilterPredicate,
            soci::use(from_set, "from_set"), soci::use(from_val, "from_val"),
            soci::use(to_set, "to_set"), soci::use(to_val, "to_val"),
            soci::use(user_set, "user_set"), soci::use(user_val, "user_val"),
            soci::use(action_set, "action_set"),
            soci::use(action_val, "action_val"),
            soci::use(result_set, "result_set"),
            soci::use(result_val, "result_val"),
            soci::use(ttype_set, "ttype_set"),
            soci::use(ttype_val, "ttype_val"), soci::use(tid_set, "tid_set"),
            soci::use(tid_val, "tid_val"), soci::into(total);

        const std::string page_sql =
            std::string("SELECT id, occurred_at, console_user, transport, "
                        "action, target_type, target_id, source_ip_hash, "
                        "result, request_id, metadata_json FROM admin_audit_log")
            + kFilterPredicate
            + " ORDER BY occurred_at DESC, seq DESC, id DESC "
              "LIMIT :limit OFFSET :offset";
        soci::rowset<soci::row> rs = (session_.prepare << page_sql,
                                      soci::use(from_set, "from_set"),
                                      soci::use(from_val, "from_val"),
                                      soci::use(to_set, "to_set"),
                                      soci::use(to_val, "to_val"),
                                      soci::use(user_set, "user_set"),
                                      soci::use(user_val, "user_val"),
                                      soci::use(action_set, "action_set"),
                                      soci::use(action_val, "action_val"),
                                      soci::use(result_set, "result_set"),
                                      soci::use(result_val, "result_val"),
                                      soci::use(ttype_set, "ttype_set"),
                                      soci::use(ttype_val, "ttype_val"),
                                      soci::use(tid_set, "tid_set"),
                                      soci::use(tid_val, "tid_val"),
                                      soci::use(limit, "limit"),
                                      soci::use(offset, "offset"));

        AdminAuditPage page;
        page.total = static_cast<std::size_t>(total < 0 ? 0 : total);
        for (const auto& r : rs) {
            page.items.push_back(row_from_soci(r));
        }
        *out = std::move(page);
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlAdminAuditRepository::deleteOlderThan(std::int64_t cutoff_epoch_s,
                                              std::size_t max_rows,
                                              std::size_t* deleted,
                                              std::string* error)
{
    if (deleted != nullptr) {
        *deleted = 0;
    }
    if (max_rows == 0) {
        return true;  // defensive no-op: never a "delete all"
    }

    const long long cutoff = static_cast<long long>(cutoff_epoch_s);
    // Clamp the batch into int range for the bound :limit (batches are small).
    const int limit = static_cast<int>(
        std::min<std::size_t>(max_rows, static_cast<std::size_t>(1) << 30));

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // Bounded, time-only delete: select the oldest ids under the cutoff and
        // delete exactly those. Portable across SQLite and PostgreSQL (neither
        // supports `DELETE ... LIMIT`). All inputs are bound, never
        // concatenated.
        soci::statement st =
            (session_.prepare << "DELETE FROM admin_audit_log WHERE id IN ("
                                 "SELECT id FROM admin_audit_log WHERE "
                                 "occurred_at < :cutoff "
                                 "ORDER BY occurred_at ASC LIMIT :limit)",
             soci::use(cutoff, "cutoff"),
             soci::use(limit, "limit"));
        st.execute(true);
        const long long affected = st.get_affected_rows();
        if (deleted != nullptr) {
            *deleted = static_cast<std::size_t>(affected < 0 ? 0 : affected);
        }
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

}  // namespace url_shortener::storage::sql
