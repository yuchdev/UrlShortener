#include <cstdint>
#include <string>

#include "url_shortener/storage/sql/sql_visitor_profile_repository.hpp"

#include <soci/postgresql/soci-postgresql.h>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "sql_identity_internal.hpp"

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
 * @brief The fixed `ORDER BY` column literal for a validated sort field (never
 * client text; T-170).
 * @param sort_by The validated sort field.
 * @return The column identifier literal.
 */
const char* sort_column(VisitorSortBy sort_by)
{
    switch (sort_by) {
        case VisitorSortBy::first_seen_at:
            return "first_seen_at";
        case VisitorSortBy::redirect_count:
            return "redirect_count";
        case VisitorSortBy::current_risk_score:
            return "current_risk_score";
        case VisitorSortBy::last_seen_at:
            break;
    }
    return "last_seen_at";
}

/**
 * @brief Materializes a visitor-profile summary from a dynamic SOCI row.
 * @param r The row with the `visitor_profile` columns.
 * @return The reconstructed record.
 */
VisitorProfileRecord profile_from_row(const soci::row& r)
{
    VisitorProfileRecord rec;
    rec.id = r.get<std::string>("id");
    rec.primary_fingerprint_id = get_text_or_empty(r, "primary_fingerprint_id");
    rec.first_seen_at = r.get<long long>("first_seen_at");
    rec.last_seen_at = r.get<long long>("last_seen_at");
    rec.redirect_count =
        static_cast<std::uint64_t>(r.get<long long>("redirect_count"));
    rec.known_fingerprint_count =
        static_cast<std::uint64_t>(r.get<long long>("known_fingerprint_count"));
    rec.known_ip_count =
        static_cast<std::uint64_t>(r.get<long long>("known_ip_count"));
    rec.regeneration_attempt_count = static_cast<std::uint64_t>(
        r.get<long long>("regeneration_attempt_count"));
    rec.current_risk_score =
        static_cast<std::uint32_t>(r.get<long long>("current_risk_score"));
    rec.current_risk_level = r.get<std::string>("current_risk_level");
    return rec;
}

}  // namespace

SqlVisitorProfileRepository::SqlVisitorProfileRepository(const std::string& dsn,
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

bool SqlVisitorProfileRepository::List(const VisitorListQuery& query,
                                       VisitorListPage* out,
                                       std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }

    const int risk_set = query.risk_level.empty() ? 0 : 1;
    const std::string risk_val = query.risk_level;
    const int limit = static_cast<int>(query.limit == 0 ? 50 : query.limit);
    const int offset = static_cast<int>(query.offset);
    const std::string order_by = std::string(" ORDER BY ")
        + sort_column(query.sort_by) + (query.descending ? " DESC" : " ASC")
        + ", id DESC";

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        long long total = 0;
        session_ << "SELECT COUNT(*) FROM visitor_profile"
                    " WHERE (:risk_set = 0 OR current_risk_level = :risk_val)",
            soci::use(risk_set, "risk_set"), soci::use(risk_val, "risk_val"),
            soci::into(total);

        const std::string page_sql =
            std::string(
                "SELECT id, primary_fingerprint_id, first_seen_at, "
                "last_seen_at, redirect_count, known_fingerprint_count, "
                "known_ip_count, regeneration_attempt_count, "
                "current_risk_score, current_risk_level "
                "FROM visitor_profile"
                " WHERE (:risk_set = 0 OR current_risk_level = :risk_val)")
            + order_by + " LIMIT :limit OFFSET :offset";
        soci::rowset<soci::row> rs = (session_.prepare << page_sql,
                                      soci::use(risk_set, "risk_set"),
                                      soci::use(risk_val, "risk_val"),
                                      soci::use(limit, "limit"),
                                      soci::use(offset, "offset"));

        VisitorListPage page;
        page.total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
        for (const auto& r : rs) {
            page.items.push_back(profile_from_row(r));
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

bool SqlVisitorProfileRepository::GetById(const std::string& id,
                                          VisitorProfileRecord* out,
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
            (session_.prepare
                 << "SELECT id, primary_fingerprint_id, "
                    "first_seen_at, last_seen_at, redirect_count, "
                    "known_fingerprint_count, known_ip_count, "
                    "regeneration_attempt_count, current_risk_score, "
                    "current_risk_level FROM visitor_profile "
                    "WHERE id = :id",
             soci::use(id_val, "id"));
        for (const auto& r : rs) {
            *out = profile_from_row(r);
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

bool SqlVisitorProfileRepository::ListRelated(const std::string& id,
                                              VisitorRelation relation,
                                              std::size_t offset,
                                              std::size_t limit,
                                              VisitorRelatedPage* out,
                                              std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    out->fingerprints.clear();
    out->ips.clear();
    out->events.clear();
    out->total = 0;

    const std::string id_val = id;
    const int lim = static_cast<int>(limit == 0 ? 50 : limit);
    const int off = static_cast<int>(offset);

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        switch (relation) {
            case VisitorRelation::fingerprints: {
                long long total = 0;
                session_ << "SELECT COUNT(*) FROM fingerprint "
                            "WHERE visitor_profile_id = :id",
                    soci::use(id_val, "id"), soci::into(total);
                out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
                soci::rowset<soci::row> rs =
                    (session_.prepare << "SELECT id, provider, confidence, "
                                         "last_seen_at, current_risk_level "
                                         "FROM fingerprint "
                                         "WHERE visitor_profile_id = :id "
                                         "ORDER BY last_seen_at DESC, id DESC "
                                         "LIMIT :limit OFFSET :offset",
                     soci::use(id_val, "id"),
                     soci::use(lim, "limit"),
                     soci::use(off, "offset"));
                for (const auto& r : rs) {
                    RelatedFingerprint fp;
                    fp.id = r.get<std::string>("id");
                    fp.provider = r.get<std::string>("provider");
                    fp.confidence = r.get<double>("confidence");
                    fp.last_seen_at = r.get<long long>("last_seen_at");
                    fp.current_risk_level =
                        r.get<std::string>("current_risk_level");
                    out->fingerprints.push_back(std::move(fp));
                }
                return true;
            }
            case VisitorRelation::ips: {
                long long total = 0;
                session_
                    << "SELECT COUNT(DISTINCT te.ip_id) FROM tracking_event te "
                       "WHERE te.visitor_profile_id = :id "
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
                            "WHERE te.visitor_profile_id = :id "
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
            case VisitorRelation::events: {
                long long total = 0;
                session_ << "SELECT COUNT(*) FROM tracking_event "
                            "WHERE visitor_profile_id = :id",
                    soci::use(id_val, "id"), soci::into(total);
                out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
                soci::rowset<soci::row> rs =
                    (session_.prepare
                         << "SELECT occurred_at, slug, risk_level, "
                            "referrer_bounded FROM tracking_event "
                            "WHERE visitor_profile_id = :id "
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
        }
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlVisitorProfileRepository::Upsert(const VisitorProfileRecord& record,
                                         std::string* error)
{
    if (record.id.empty()) {
        if (error != nullptr) {
            *error = "visitor profile id is empty";
        }
        return false;
    }

    std::string id = record.id;
    std::string primary = record.primary_fingerprint_id;
    soci::indicator primary_ind = primary.empty() ? soci::i_null : soci::i_ok;
    long long first_seen = record.first_seen_at;
    long long last_seen = record.last_seen_at;
    long long redirects = static_cast<long long>(record.redirect_count);
    long long fp_count = static_cast<long long>(record.known_fingerprint_count);
    long long ip_count = static_cast<long long>(record.known_ip_count);
    long long regen = static_cast<long long>(record.regeneration_attempt_count);
    int risk_score = static_cast<int>(record.current_risk_score);
    std::string risk_level = record.current_risk_level;

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // Dialect-neutral upsert: replace within one transaction (delete then
        // insert). Not on the read path; called only by Task 06.0's writer.
        soci::transaction tx(session_);
        session_ << "DELETE FROM visitor_profile WHERE id = :id",
            soci::use(id, "id");
        session_ << "INSERT INTO visitor_profile (id, primary_fingerprint_id, "
                    "first_seen_at, last_seen_at, redirect_count, "
                    "known_fingerprint_count, known_ip_count, "
                    "regeneration_attempt_count, current_risk_score, "
                    "current_risk_level) VALUES (:id, :primary, :first_seen, "
                    ":last_seen, :redirects, :fp_count, :ip_count, :regen, "
                    ":risk_score, :risk_level)",
            soci::use(id, "id"), soci::use(primary, primary_ind, "primary"),
            soci::use(first_seen, "first_seen"),
            soci::use(last_seen, "last_seen"),
            soci::use(redirects, "redirects"), soci::use(fp_count, "fp_count"),
            soci::use(ip_count, "ip_count"), soci::use(regen, "regen"),
            soci::use(risk_score, "risk_score"),
            soci::use(risk_level, "risk_level");
        tx.commit();
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlVisitorProfileRepository::BumpCounters(const std::string& id,
                                               const VisitorCounterDelta& delta,
                                               bool* found,
                                               std::string* error)
{
    if (found == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    if (id.empty()) {
        if (error != nullptr) {
            *error = "visitor profile id is empty";
        }
        return false;
    }

    std::string id_val = id;
    long long d_redirect = static_cast<long long>(delta.redirect_count);
    long long d_fp = static_cast<long long>(delta.known_fingerprint_count);
    long long d_ip = static_cast<long long>(delta.known_ip_count);
    long long d_regen =
        static_cast<long long>(delta.regeneration_attempt_count);
    // The new timestamp is bound under two distinct names (the `CASE`
    // references it twice) so no backend sees a repeated named placeholder.
    long long last_seen_cmp = delta.last_seen_at;
    long long last_seen_set = delta.last_seen_at;

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // One bound, atomic UPDATE: every counter is incremented in place
        // (`col = col + :delta`) so concurrent tracking writes accumulate, and
        // `last_seen_at` only ever advances. The risk columns are untouched
        // (T-180). All predicates/values are bound parameters.
        soci::statement st =
            (session_.prepare
                 << "UPDATE visitor_profile SET "
                    "redirect_count = redirect_count + :d_redirect,"
                    "known_fingerprint_count = known_fingerprint_count + :d_fp,"
                    "known_ip_count = known_ip_count + :d_ip,"
                    "regeneration_attempt_count = "
                    "regeneration_attempt_count + :d_regen,"
                    "last_seen_at = CASE WHEN :last_seen_cmp > last_seen_at "
                    "THEN :last_seen_set ELSE last_seen_at END "
                    "WHERE id = :id",
             soci::use(d_redirect, "d_redirect"),
             soci::use(d_fp, "d_fp"),
             soci::use(d_ip, "d_ip"),
             soci::use(d_regen, "d_regen"),
             soci::use(last_seen_cmp, "last_seen_cmp"),
             soci::use(last_seen_set, "last_seen_set"),
             soci::use(id_val, "id"));
        st.execute(true);
        *found = st.get_affected_rows() > 0;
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
