#include <cstdint>
#include <string>

#include "url_shortener/storage/sql/sql_fingerprint_repository.hpp"

#include <soci/postgresql/soci-postgresql.h>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "sql_identity_internal.hpp"
#include "url_shortener/storage/identity_id.hpp"

namespace url_shortener
{
namespace storage
{
namespace sql
{

namespace
{

using detail::get_text_or_empty;
using detail::is_postgres_dsn;

/**
 * @brief Splits a stored compact comma-separated reason list into its codes.
 * @param csv The stored `current_risk_reasons` value (e.g. `bad_bot_detected,
 * many_fingerprints_from_same_ip`); empty yields an empty vector.
 * @return The individual reason codes in stored order; empty tokens are
 * dropped.
 */
std::vector<std::string> split_reasons(const std::string& csv)
{
    std::vector<std::string> out;
    std::string::size_type start = 0;
    while (start <= csv.size()) {
        const std::string::size_type comma = csv.find(',', start);
        const std::string::size_type end =
            comma == std::string::npos ? csv.size() : comma;
        if (end > start) {
            out.push_back(csv.substr(start, end - start));
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return out;
}

/**
 * @brief Joins reason codes into the compact comma-separated stored form.
 * @param reasons The reason codes (already allowlisted snake_case labels with
 * no commas).
 * @return The joined value (empty for an empty input).
 */
std::string join_reasons(const std::vector<std::string>& reasons)
{
    std::string out;
    for (const std::string& reason : reasons) {
        if (reason.empty()) {
            continue;
        }
        if (!out.empty()) {
            out += ",";
        }
        out += reason;
    }
    return out;
}

/**
 * @brief The fixed `ORDER BY` column literal for a validated sort field (never
 * client text; T-170).
 * @param sort_by The validated sort field.
 * @return The column identifier literal.
 */
const char* sort_column(FingerprintSortBy sort_by)
{
    switch (sort_by) {
        case FingerprintSortBy::first_seen_at:
            return "first_seen_at";
        case FingerprintSortBy::redirect_count:
            return "redirect_count";
        case FingerprintSortBy::current_risk_score:
            return "current_risk_score";
        case FingerprintSortBy::confidence:
            return "confidence";
        case FingerprintSortBy::last_seen_at:
            break;
    }
    return "last_seen_at";
}

/**
 * @brief Materializes a fingerprint summary from a dynamic SOCI row (the hash
 * columns are never selected, so they stay empty on the read path; T-168).
 * @param r The row with the `fingerprint` summary columns.
 * @return The reconstructed record.
 */
FingerprintRecord fingerprint_from_row(const soci::row& r)
{
    FingerprintRecord rec;
    rec.id = r.get<std::string>("id");
    rec.visitor_profile_id = get_text_or_empty(r, "visitor_profile_id");
    rec.provider = r.get<std::string>("provider");
    rec.confidence = r.get<double>("confidence");
    rec.first_seen_at = r.get<long long>("first_seen_at");
    rec.last_seen_at = r.get<long long>("last_seen_at");
    rec.redirect_count =
        static_cast<std::uint64_t>(r.get<long long>("redirect_count"));
    rec.current_risk_score =
        static_cast<std::uint32_t>(r.get<long long>("current_risk_score"));
    rec.current_risk_level = r.get<std::string>("current_risk_level");
    rec.risk_reasons =
        split_reasons(get_text_or_empty(r, "current_risk_reasons"));
    return rec;
}

///< The fixed list of summary columns selected by List/GetById (no hashes). The
///< reason codes ride along with the summary so `fingerprint.get` returns them
///< without a second read; the list serializer simply omits them.
constexpr const char* k_summary_columns =
    "id, visitor_profile_id, provider, confidence, first_seen_at, "
    "last_seen_at, redirect_count, current_risk_score, current_risk_level, "
    "current_risk_reasons";

}  // namespace

SqlFingerprintRepository::SqlFingerprintRepository(const std::string& dsn,
                                                   int busy_timeout_ms)
{
    is_postgres_ = is_postgres_dsn(dsn);
    if (is_postgres_) {
        session_.open(soci::postgresql, dsn);
    }
    else {
        session_.open(soci::sqlite3, dsn);
        session_ << "PRAGMA busy_timeout = " + std::to_string(busy_timeout_ms)
                + ";";
    }
}

bool SqlFingerprintRepository::List(const FingerprintListQuery& query,
                                    FingerprintListPage* out,
                                    std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }

    const int provider_set = query.provider.empty() ? 0 : 1;
    const std::string provider_val = query.provider;
    const int risk_set = query.risk_level.empty() ? 0 : 1;
    const std::string risk_val = query.risk_level;
    const int limit = static_cast<int>(query.limit == 0 ? 50 : query.limit);
    const int offset = static_cast<int>(query.offset);
    const std::string order_by = std::string(" ORDER BY ")
        + sort_column(query.sort_by) + (query.descending ? " DESC" : " ASC")
        + ", id DESC";
    const std::string where =
        " WHERE (:provider_set = 0 OR provider = :provider_val)"
        " AND (:risk_set = 0 OR current_risk_level = :risk_val)";

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        long long total = 0;
        session_ << "SELECT COUNT(*) FROM fingerprint" + where,
            soci::use(provider_set, "provider_set"),
            soci::use(provider_val, "provider_val"),
            soci::use(risk_set, "risk_set"), soci::use(risk_val, "risk_val"),
            soci::into(total);

        const std::string page_sql = std::string("SELECT ") + k_summary_columns
            + " FROM fingerprint" + where + order_by
            + " LIMIT :limit OFFSET :offset";
        soci::rowset<soci::row> rs = (session_.prepare << page_sql,
                                      soci::use(provider_set, "provider_set"),
                                      soci::use(provider_val, "provider_val"),
                                      soci::use(risk_set, "risk_set"),
                                      soci::use(risk_val, "risk_val"),
                                      soci::use(limit, "limit"),
                                      soci::use(offset, "offset"));

        FingerprintListPage page;
        page.total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
        for (const auto& r : rs) {
            page.items.push_back(fingerprint_from_row(r));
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

bool SqlFingerprintRepository::GetById(const std::string& id,
                                       FingerprintRecord* out,
                                       bool* found,
                                       std::string* error)
{
    if (out == nullptr || found == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    const std::string id_val = id;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        soci::rowset<soci::row> rs =
            (session_.prepare << std::string("SELECT ") + k_summary_columns
                     + " FROM fingerprint WHERE id = :id",
             soci::use(id_val, "id"));
        for (const auto& r : rs) {
            *out = fingerprint_from_row(r);
            *found = true;
            return true;
        }
        *found = false;
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlFingerprintRepository::ListSignals(const std::string& id,
                                           std::vector<FingerprintSignal>* out,
                                           std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    out->clear();
    const std::string id_val = id;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        soci::rowset<soci::row> rs =
            (session_.prepare << "SELECT signal_name, signal_value_bounded "
                                 "FROM fingerprint_signal "
                                 "WHERE fingerprint_id = :id "
                                 "ORDER BY signal_name ASC",
             soci::use(id_val, "id"));
        for (const auto& r : rs) {
            FingerprintSignal s;
            s.name = r.get<std::string>("signal_name");
            s.value = r.get<std::string>("signal_value_bounded");
            out->push_back(std::move(s));
        }
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlFingerprintRepository::ListRelated(const std::string& id,
                                           FingerprintRelation relation,
                                           std::size_t offset,
                                           std::size_t limit,
                                           FingerprintRelatedPage* out,
                                           std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    out->events.clear();
    out->ips.clear();
    out->regenerations.clear();
    out->total = 0;

    const std::string id_val = id;
    const int lim = static_cast<int>(limit == 0 ? 50 : limit);
    const int off = static_cast<int>(offset);

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        switch (relation) {
            case FingerprintRelation::events: {
                long long total = 0;
                session_ << "SELECT COUNT(*) FROM tracking_event "
                            "WHERE fingerprint_id = :id",
                    soci::use(id_val, "id"), soci::into(total);
                out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
                soci::rowset<soci::row> rs =
                    (session_.prepare
                         << "SELECT occurred_at, slug, risk_level, "
                            "referrer_bounded FROM tracking_event "
                            "WHERE fingerprint_id = :id "
                            "ORDER BY occurred_at DESC, id DESC "
                            "LIMIT :limit OFFSET :offset",
                     soci::use(id_val, "id"),
                     soci::use(lim, "limit"),
                     soci::use(off, "offset"));
                for (const auto& r : rs) {
                    RelatedEvent ev;
                    ev.occurred_at = r.get<long long>("occurred_at");
                    ev.slug = r.get<std::string>("slug");
                    ev.risk_level = r.get<std::string>("risk_level");
                    ev.referrer = r.get<std::string>("referrer_bounded");
                    out->events.push_back(std::move(ev));
                }
                return true;
            }
            case FingerprintRelation::ips: {
                long long total = 0;
                session_
                    << "SELECT COUNT(DISTINCT te.ip_id) FROM tracking_event "
                       "te WHERE te.fingerprint_id = :id "
                       "AND te.ip_id IS NOT NULL",
                    soci::use(id_val, "id"), soci::into(total);
                out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
                soci::rowset<soci::row> rs =
                    (session_.prepare
                         << "SELECT ip.id AS id, ip.ip_coarse AS ip_coarse, "
                            "ip.last_seen_at AS last_seen_at, "
                            "ip.current_risk_level AS current_risk_level "
                            "FROM ip_address ip WHERE ip.id IN ("
                            "SELECT DISTINCT te.ip_id FROM tracking_event te "
                            "WHERE te.fingerprint_id = :id "
                            "AND te.ip_id IS NOT NULL) "
                            "ORDER BY ip.last_seen_at DESC, ip.id DESC "
                            "LIMIT :limit OFFSET :offset",
                     soci::use(id_val, "id"),
                     soci::use(lim, "limit"),
                     soci::use(off, "offset"));
                for (const auto& r : rs) {
                    RelatedIp ip;
                    ip.id = r.get<std::string>("id");
                    ip.ip_coarse = r.get<std::string>("ip_coarse");
                    ip.last_seen_at = r.get<long long>("last_seen_at");
                    ip.current_risk_level =
                        r.get<std::string>("current_risk_level");
                    out->ips.push_back(std::move(ip));
                }
                return true;
            }
            case FingerprintRelation::regenerations: {
                long long total = 0;
                session_
                    << "SELECT COUNT(*) FROM fingerprint_regeneration_event "
                       "WHERE fingerprint_id = :id",
                    soci::use(id_val, "id"), soci::into(total);
                out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
                soci::rowset<soci::row> rs =
                    (session_.prepare << "SELECT occurred_at FROM "
                                         "fingerprint_regeneration_event "
                                         "WHERE fingerprint_id = :id "
                                         "ORDER BY occurred_at DESC, id DESC "
                                         "LIMIT :limit OFFSET :offset",
                     soci::use(id_val, "id"),
                     soci::use(lim, "limit"),
                     soci::use(off, "offset"));
                for (const auto& r : rs) {
                    RelatedRegeneration rg;
                    rg.occurred_at = r.get<long long>("occurred_at");
                    out->regenerations.push_back(rg);
                }
                return true;
            }
        }
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlFingerprintRepository::Upsert(const FingerprintRecord& record,
                                      std::string* error)
{
    if (record.id.empty()) {
        if (error != nullptr) {
            *error = "fingerprint id is empty";
        }
        return false;
    }
    std::string id = record.id;
    std::string visitor = record.visitor_profile_id;
    soci::indicator visitor_ind = visitor.empty() ? soci::i_null : soci::i_ok;
    std::string provider = record.provider;
    std::string fingerprint_hash = record.fingerprint_hash;
    std::string visitor_id_hash = record.visitor_id_hash;
    double confidence = record.confidence;
    long long first_seen = record.first_seen_at;
    long long last_seen = record.last_seen_at;
    long long redirects = static_cast<long long>(record.redirect_count);
    int risk_score = static_cast<int>(record.current_risk_score);
    std::string risk_level = record.current_risk_level;
    std::string risk_reasons = join_reasons(record.risk_reasons);

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        soci::transaction tx(session_);
        session_ << "DELETE FROM fingerprint WHERE id = :id",
            soci::use(id, "id");
        session_
            << "INSERT INTO fingerprint (id, visitor_profile_id, provider, "
               "fingerprint_hash, visitor_id_hash, confidence, "
               "first_seen_at, last_seen_at, redirect_count, "
               "current_risk_score, current_risk_level, "
               "current_risk_reasons) VALUES "
               "(:id, :visitor, :provider, :fp_hash, :vid_hash, "
               ":confidence, :first_seen, :last_seen, :redirects, "
               ":risk_score, :risk_level, :risk_reasons)",
            soci::use(id, "id"), soci::use(visitor, visitor_ind, "visitor"),
            soci::use(provider, "provider"),
            soci::use(fingerprint_hash, "fp_hash"),
            soci::use(visitor_id_hash, "vid_hash"),
            soci::use(confidence, "confidence"),
            soci::use(first_seen, "first_seen"),
            soci::use(last_seen, "last_seen"),
            soci::use(redirects, "redirects"),
            soci::use(risk_score, "risk_score"),
            soci::use(risk_level, "risk_level"),
            soci::use(risk_reasons, "risk_reasons");
        tx.commit();
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlFingerprintRepository::AppendSignal(const std::string& fingerprint_id,
                                            const FingerprintSignal& signal,
                                            long long created_at,
                                            std::string* error)
{
    if (fingerprint_id.empty()) {
        if (error != nullptr) {
            *error = "fingerprint id is empty";
        }
        return false;
    }
    std::string id = generateIdentityId();
    if (id.empty()) {
        if (error != nullptr) {
            *error = "failed to generate signal id";
        }
        return false;
    }
    std::string fp_id = fingerprint_id;
    std::string name = signal.name;
    std::string value = signal.value;
    long long created = created_at;

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // Upsert on (fingerprint_id, signal_name): one row per signal name, the
        // latest value wins (Task 06.0 defect — the writer previously appended
        // a row per event, so a fingerprint seen N times returned N copies of
        // each signal). Portable delete-then-insert in one transaction (no
        // reliance on a backend-specific ON CONFLICT clause or a composite
        // unique index).
        soci::transaction tx(session_);
        session_
            << "DELETE FROM fingerprint_signal WHERE fingerprint_id = :fp_id "
               "AND signal_name = :name",
            soci::use(fp_id, "fp_id"), soci::use(name, "name");
        session_ << "INSERT INTO fingerprint_signal (id, fingerprint_id, "
                    "signal_name, signal_value_bounded, created_at) VALUES "
                    "(:id, :fp_id, :name, :value, :created)",
            soci::use(id, "id"), soci::use(fp_id, "fp_id"),
            soci::use(name, "name"), soci::use(value, "value"),
            soci::use(created, "created");
        tx.commit();
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlFingerprintRepository::RecordRegeneration(
    const std::string& visitor_profile_id,
    const std::string& fingerprint_id,
    long long occurred_at,
    std::string* error)
{
    std::string id = generateIdentityId();
    if (id.empty()) {
        if (error != nullptr) {
            *error = "failed to generate regeneration id";
        }
        return false;
    }
    std::string visitor = visitor_profile_id;
    std::string fp_id = fingerprint_id;
    soci::indicator fp_ind = fp_id.empty() ? soci::i_null : soci::i_ok;
    long long occurred = occurred_at;

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        session_ << "INSERT INTO fingerprint_regeneration_event (id, "
                    "visitor_profile_id, fingerprint_id, occurred_at) VALUES "
                    "(:id, :visitor, :fp_id, :occurred)",
            soci::use(id, "id"), soci::use(visitor, "visitor"),
            soci::use(fp_id, fp_ind, "fp_id"), soci::use(occurred, "occurred");
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlFingerprintRepository::GetByFingerprintHash(
    const std::string& fingerprint_hash,
    FingerprintRecord* out,
    bool* found,
    std::string* error)
{
    if (out == nullptr || found == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    if (fingerprint_hash.empty()) {
        if (error != nullptr) {
            *error = "fingerprint_hash is empty";
        }
        return false;
    }
    const std::string hash = fingerprint_hash;

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        soci::row r;
        const std::string sql = std::string("SELECT ") + k_summary_columns
            + " FROM fingerprint WHERE fingerprint_hash = :h LIMIT 1";
        soci::statement st =
            (session_.prepare << sql, soci::use(hash, "h"), soci::into(r));
        st.execute(true);
        if (!session_.got_data()) {
            *found = false;
            return true;
        }
        *out = fingerprint_from_row(r);
        *found = true;
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlFingerprintRepository::FindVisitorIdByVisitorHash(
    const std::string& visitor_id_hash,
    std::string* out_visitor_id,
    bool* found,
    std::string* error)
{
    if (out_visitor_id == nullptr || found == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    if (visitor_id_hash.empty()) {
        if (error != nullptr) {
            *error = "visitor_id_hash is empty";
        }
        return false;
    }
    const std::string hash = visitor_id_hash;

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        soci::row r;
        soci::statement st =
            (session_.prepare << "SELECT visitor_profile_id FROM fingerprint "
                                 "WHERE visitor_id_hash = :h LIMIT 1",
             soci::use(hash, "h"),
             soci::into(r));
        st.execute(true);
        if (!session_.got_data()) {
            out_visitor_id->clear();
            *found = false;
            return true;
        }
        *out_visitor_id = get_text_or_empty(r, "visitor_profile_id");
        *found = true;
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
