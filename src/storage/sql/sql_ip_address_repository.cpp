#include <cstdint>
#include <string>

#include "url_shortener/storage/sql/sql_ip_address_repository.hpp"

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

using detail::is_postgres_dsn;

/**
 * @brief The fixed `ORDER BY` column literal for a validated sort field (never
 * client text; T-170).
 * @param sort_by The validated sort field.
 * @return The column identifier literal.
 */
const char* sort_column(IpSortBy sort_by)
{
    switch (sort_by) {
        case IpSortBy::first_seen_at:
            return "first_seen_at";
        case IpSortBy::redirect_count:
            return "redirect_count";
        case IpSortBy::current_risk_score:
            return "current_risk_score";
        case IpSortBy::last_seen_at:
            break;
    }
    return "last_seen_at";
}

/**
 * @brief Materializes an IP summary from a dynamic SOCI row (the `ip_hash`
 * column is never selected, so it stays empty on the read path; T-168/T-169).
 * @param r The row with the `ip_address` summary columns.
 * @return The reconstructed record.
 */
IpRecord ip_from_row(const soci::row& r)
{
    IpRecord rec;
    rec.id = r.get<std::string>("id");
    rec.ip_coarse = r.get<std::string>("ip_coarse");
    rec.first_seen_at = r.get<long long>("first_seen_at");
    rec.last_seen_at = r.get<long long>("last_seen_at");
    rec.redirect_count =
        static_cast<std::uint64_t>(r.get<long long>("redirect_count"));
    rec.current_risk_score =
        static_cast<std::uint32_t>(r.get<long long>("current_risk_score"));
    rec.current_risk_level = r.get<std::string>("current_risk_level");
    return rec;
}

///< The fixed list of summary columns selected by List/GetById (no `ip_hash`).
constexpr const char* k_summary_columns =
    "id, ip_coarse, first_seen_at, last_seen_at, redirect_count, "
    "current_risk_score, current_risk_level";

}  // namespace

SqlIpAddressRepository::SqlIpAddressRepository(const std::string& dsn,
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

bool SqlIpAddressRepository::List(const IpListQuery& query,
                                  IpListPage* out,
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
    const std::string where =
        " WHERE (:risk_set = 0 OR current_risk_level = :risk_val)";

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        long long total = 0;
        session_ << "SELECT COUNT(*) FROM ip_address" + where,
            soci::use(risk_set, "risk_set"), soci::use(risk_val, "risk_val"),
            soci::into(total);

        const std::string page_sql = std::string("SELECT ") + k_summary_columns
            + " FROM ip_address" + where + order_by
            + " LIMIT :limit OFFSET :offset";
        soci::rowset<soci::row> rs = (session_.prepare << page_sql,
                                      soci::use(risk_set, "risk_set"),
                                      soci::use(risk_val, "risk_val"),
                                      soci::use(limit, "limit"),
                                      soci::use(offset, "offset"));

        IpListPage page;
        page.total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
        for (const auto& r : rs) {
            page.items.push_back(ip_from_row(r));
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

bool SqlIpAddressRepository::GetById(const std::string& id,
                                     IpRecord* out,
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
                     + " FROM ip_address WHERE id = :id",
             soci::use(id_val, "id"));
        for (const auto& r : rs) {
            *out = ip_from_row(r);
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

bool SqlIpAddressRepository::ListRelated(const std::string& id,
                                         IpRelation relation,
                                         std::size_t offset,
                                         std::size_t limit,
                                         IpRelatedPage* out,
                                         std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    out->events.clear();
    out->fingerprints.clear();
    out->visitors.clear();
    out->total = 0;

    const std::string id_val = id;
    const int lim = static_cast<int>(limit == 0 ? 50 : limit);
    const int off = static_cast<int>(offset);

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        switch (relation) {
            case IpRelation::events: {
                long long total = 0;
                session_ << "SELECT COUNT(*) FROM tracking_event "
                            "WHERE ip_id = :id",
                    soci::use(id_val, "id"), soci::into(total);
                out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
                soci::rowset<soci::row> rs =
                    (session_.prepare
                         << "SELECT occurred_at, slug, risk_level, "
                            "referrer_bounded FROM tracking_event "
                            "WHERE ip_id = :id "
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
            case IpRelation::fingerprints: {
                long long total = 0;
                session_ << "SELECT COUNT(DISTINCT te.fingerprint_id) FROM "
                            "tracking_event te WHERE te.ip_id = :id "
                            "AND te.fingerprint_id IS NOT NULL",
                    soci::use(id_val, "id"), soci::into(total);
                out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
                soci::rowset<soci::row> rs =
                    (session_.prepare
                         << "SELECT fp.id AS id, fp.provider AS provider, "
                            "fp.confidence AS confidence, "
                            "fp.last_seen_at AS last_seen_at, "
                            "fp.current_risk_level AS current_risk_level "
                            "FROM fingerprint fp WHERE fp.id IN ("
                            "SELECT DISTINCT te.fingerprint_id FROM "
                            "tracking_event te WHERE te.ip_id = :id "
                            "AND te.fingerprint_id IS NOT NULL) "
                            "ORDER BY fp.last_seen_at DESC, fp.id DESC "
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
            case IpRelation::visitors: {
                long long total = 0;
                session_ << "SELECT COUNT(DISTINCT te.visitor_profile_id) FROM "
                            "tracking_event te WHERE te.ip_id = :id "
                            "AND te.visitor_profile_id IS NOT NULL",
                    soci::use(id_val, "id"), soci::into(total);
                out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
                soci::rowset<soci::row> rs =
                    (session_.prepare
                         << "SELECT vp.id AS id, "
                            "vp.last_seen_at AS last_seen_at, "
                            "vp.redirect_count AS redirect_count, "
                            "vp.current_risk_level AS current_risk_level "
                            "FROM visitor_profile vp WHERE vp.id IN ("
                            "SELECT DISTINCT te.visitor_profile_id FROM "
                            "tracking_event te WHERE te.ip_id = :id "
                            "AND te.visitor_profile_id IS NOT NULL) "
                            "ORDER BY vp.last_seen_at DESC, vp.id DESC "
                            "LIMIT :limit OFFSET :offset",
                     soci::use(id_val, "id"),
                     soci::use(lim, "limit"),
                     soci::use(off, "offset"));
                for (const auto& r : rs) {
                    RelatedVisitor v;
                    v.id = r.get<std::string>("id");
                    v.last_seen_at = r.get<long long>("last_seen_at");
                    v.redirect_count = static_cast<std::uint64_t>(
                        r.get<long long>("redirect_count"));
                    v.current_risk_level =
                        r.get<std::string>("current_risk_level");
                    out->visitors.push_back(std::move(v));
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

bool SqlIpAddressRepository::Upsert(const IpRecord& record, std::string* error)
{
    if (record.id.empty()) {
        if (error != nullptr) {
            *error = "ip id is empty";
        }
        return false;
    }
    std::string id = record.id;
    std::string ip_hash = record.ip_hash;
    std::string ip_coarse = record.ip_coarse;
    long long first_seen = record.first_seen_at;
    long long last_seen = record.last_seen_at;
    long long redirects = static_cast<long long>(record.redirect_count);
    int risk_score = static_cast<int>(record.current_risk_score);
    std::string risk_level = record.current_risk_level;

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        soci::transaction tx(session_);
        session_ << "DELETE FROM ip_address WHERE id = :id",
            soci::use(id, "id");
        session_ << "INSERT INTO ip_address (id, ip_hash, ip_coarse, "
                    "first_seen_at, last_seen_at, redirect_count, "
                    "current_risk_score, current_risk_level) VALUES "
                    "(:id, :ip_hash, :ip_coarse, :first_seen, :last_seen, "
                    ":redirects, :risk_score, :risk_level)",
            soci::use(id, "id"), soci::use(ip_hash, "ip_hash"),
            soci::use(ip_coarse, "ip_coarse"),
            soci::use(first_seen, "first_seen"),
            soci::use(last_seen, "last_seen"),
            soci::use(redirects, "redirects"),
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

bool SqlIpAddressRepository::GetByIpHash(const std::string& ip_hash,
                                         IpRecord* out,
                                         bool* found,
                                         std::string* error)
{
    if (out == nullptr || found == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    if (ip_hash.empty()) {
        if (error != nullptr) {
            *error = "ip_hash is empty";
        }
        return false;
    }
    const std::string hash = ip_hash;

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        soci::row r;
        const std::string sql = std::string("SELECT ") + k_summary_columns
            + " FROM ip_address WHERE ip_hash = :h LIMIT 1";
        soci::statement st =
            (session_.prepare << sql, soci::use(hash, "h"), soci::into(r));
        st.execute(true);
        if (!session_.got_data()) {
            *found = false;
            return true;
        }
        *out = ip_from_row(r);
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
