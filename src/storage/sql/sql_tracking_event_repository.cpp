#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "url_shortener/storage/sql/sql_tracking_event_repository.hpp"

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

using detail::is_postgres_dsn;
using detail::null_if_empty;

}  // namespace

SqlTrackingEventRepository::SqlTrackingEventRepository(const std::string& dsn,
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

bool SqlTrackingEventRepository::Insert(const TrackingEventRecord& record,
                                        std::string* error)
{
    if (!record.id.empty() && !isValidIdentityId(record.id)) {
        if (error != nullptr) {
            *error = "tracking event id is not a valid identity id";
        }
        return false;
    }
    std::string id = record.id;
    if (id.empty()) {
        id = generateIdentityId();
        if (id.empty()) {
            if (error != nullptr) {
                *error = "failed to generate tracking event id";
            }
            return false;
        }
    }
    std::string slug = record.slug;
    std::string link_id = record.link_id;
    std::string visitor = record.visitor_profile_id;
    std::string fingerprint = record.fingerprint_id;
    std::string ip = record.ip_id;
    int risk_score = static_cast<int>(record.risk_score);
    std::string risk_level = record.risk_level;
    std::string referrer = record.referrer_bounded;
    long long occurred_at = record.occurred_at;

    soci::indicator visitor_ind = null_if_empty(visitor);
    soci::indicator fingerprint_ind = null_if_empty(fingerprint);
    soci::indicator ip_ind = null_if_empty(ip);

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        session_ << "INSERT INTO tracking_event (id, slug, link_id, "
                    "visitor_profile_id, fingerprint_id, ip_id, risk_score, "
                    "risk_level, referrer_bounded, occurred_at) VALUES "
                    "(:id, :slug, :link_id, :visitor, :fingerprint, :ip, "
                    ":risk_score, :risk_level, :referrer, :occurred_at)",
            soci::use(id, "id"), soci::use(slug, "slug"),
            soci::use(link_id, "link_id"),
            soci::use(visitor, visitor_ind, "visitor"),
            soci::use(fingerprint, fingerprint_ind, "fingerprint"),
            soci::use(ip, ip_ind, "ip"), soci::use(risk_score, "risk_score"),
            soci::use(risk_level, "risk_level"),
            soci::use(referrer, "referrer"),
            soci::use(occurred_at, "occurred_at");
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlTrackingEventRepository::HasAny(bool* out, std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // Cheap indexed existence probe: LIMIT 1 subquery counted to 0/1, never
        // a whole-table COUNT(*) (T-173). Portable across SQLite/PostgreSQL.
        long long present = 0;
        session_ << "SELECT COUNT(*) FROM (SELECT 1 FROM tracking_event "
                    "LIMIT 1) t",
            soci::into(present);
        *out = present > 0;
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlTrackingEventRepository::PerSlugCounts(
    const AnalyticsRange& range,
    const std::vector<std::string>& slugs,
    std::map<std::string, SlugIdentityCounts>* out,
    std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    out->clear();
    if (slugs.empty()) {
        return true;
    }

    // Per-slug distinct/risk aggregate, scoped to the half-open range (Task
    // 06.0 defect 6: the figures must follow the requested window). The slug is
    // ALWAYS a bound parameter (never concatenated), and the aggregate uses the
    // `(slug, occurred_at)` index prefix, so each read is indexed,
    // time-bounded, and injection-proof (T-170/T-172). N is bounded by the page
    // size (<= 500, C3). A `to <= 0` upper bound is treated as unbounded above.
    // Counts are exact (no small-cohort suppression — owner ruling).
    const long long from = range.from_epoch_seconds;
    const long long to = range.to_epoch_seconds;
    const int to_set = to > 0 ? 1 : 0;
    const std::string sql =
        "SELECT COUNT(DISTINCT visitor_profile_id) AS uv, "
        "COUNT(DISTINCT ip_id) AS ui, "
        "COUNT(DISTINCT fingerprint_id) AS uf, "
        "COUNT(*) AS total, "
        "COUNT(CASE WHEN risk_level <> 'low' THEN 1 END) AS susp "
        "FROM tracking_event WHERE slug = :slug "
        "AND occurred_at >= :from "
        "AND (:to_set = 0 OR occurred_at < :to)";

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        for (const std::string& slug_in : slugs) {
            SlugIdentityCounts c;
            // A slug already counted (duplicate in the page) keeps its value.
            if (out->count(slug_in) != 0) {
                continue;
            }
            std::string slug = slug_in;
            long long from_b = from;
            long long to_b = to;
            int to_set_b = to_set;
            long long uv = 0;
            long long ui = 0;
            long long uf = 0;
            long long total = 0;
            long long susp = 0;
            session_ << sql, soci::use(slug, "slug"), soci::use(from_b, "from"),
                soci::use(to_set_b, "to_set"), soci::use(to_b, "to"),
                soci::into(uv), soci::into(ui), soci::into(uf),
                soci::into(total), soci::into(susp);
            c.unique_visitors = static_cast<std::uint64_t>(uv < 0 ? 0 : uv);
            c.unique_ips = static_cast<std::uint64_t>(ui < 0 ? 0 : ui);
            c.unique_fingerprints = static_cast<std::uint64_t>(uf < 0 ? 0 : uf);
            c.total_events = static_cast<std::uint64_t>(total < 0 ? 0 : total);
            c.suspicious_events =
                static_cast<std::uint64_t>(susp < 0 ? 0 : susp);
            (*out)[slug_in] = c;
        }
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlTrackingEventRepository::HasVisitorFingerprintEvent(
    const std::string& visitor_profile_id,
    const std::string& fingerprint_id,
    bool* out,
    std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    if (visitor_profile_id.empty() || fingerprint_id.empty()) {
        if (error != nullptr) {
            *error = "visitor or fingerprint id is empty";
        }
        return false;
    }
    std::string visitor = visitor_profile_id;
    std::string fp = fingerprint_id;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // Single-row LIMIT 1 existence probe over the (visitor_profile_id,
        // occurred_at) index — bounded, never a scan.
        long long present = 0;
        session_ << "SELECT COUNT(*) FROM (SELECT 1 FROM tracking_event "
                    "WHERE visitor_profile_id = :v AND fingerprint_id = :f "
                    "LIMIT 1) t",
            soci::use(visitor, "v"), soci::use(fp, "f"), soci::into(present);
        *out = present > 0;
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlTrackingEventRepository::HasVisitorIpEvent(
    const std::string& visitor_profile_id,
    const std::string& ip_id,
    bool* out,
    std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    if (visitor_profile_id.empty() || ip_id.empty()) {
        if (error != nullptr) {
            *error = "visitor or ip id is empty";
        }
        return false;
    }
    std::string visitor = visitor_profile_id;
    std::string ip = ip_id;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        long long present = 0;
        session_ << "SELECT COUNT(*) FROM (SELECT 1 FROM tracking_event "
                    "WHERE visitor_profile_id = :v AND ip_id = :i LIMIT 1) t",
            soci::use(visitor, "v"), soci::use(ip, "i"), soci::into(present);
        *out = present > 0;
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlTrackingEventRepository::DistinctIdentityCounts(
    const AnalyticsRange& range, IdentityCounts* out, std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    const long long from = range.from_epoch_seconds;
    const long long to = range.to_epoch_seconds;
    const int to_set = to > 0 ? 1 : 0;
    const int slug_set = range.slug.empty() ? 0 : 1;
    std::string slug = range.slug;
    long long from_b = from;
    long long to_b = to;
    int to_set_b = to_set;
    int slug_set_b = slug_set;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        long long uv = 0;
        long long uf = 0;
        long long ui = 0;
        session_ << "SELECT COUNT(DISTINCT visitor_profile_id) AS uv, "
                    "COUNT(DISTINCT fingerprint_id) AS uf, "
                    "COUNT(DISTINCT ip_id) AS ui "
                    "FROM tracking_event "
                    "WHERE occurred_at >= :from "
                    "AND (:to_set = 0 OR occurred_at < :to) "
                    "AND (:slug_set = 0 OR slug = :slug)",
            soci::use(from_b, "from"), soci::use(to_set_b, "to_set"),
            soci::use(to_b, "to"), soci::use(slug_set_b, "slug_set"),
            soci::use(slug, "slug"), soci::into(uv), soci::into(uf),
            soci::into(ui);
        out->unique_visitor_profiles =
            static_cast<std::uint64_t>(uv < 0 ? 0 : uv);
        out->unique_fingerprints = static_cast<std::uint64_t>(uf < 0 ? 0 : uf);
        out->unique_ips = static_cast<std::uint64_t>(ui < 0 ? 0 : ui);
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlTrackingEventRepository::RiskCounts(const AnalyticsRange& range,
                                            storage::RiskCounts* out,
                                            std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    const long long from = range.from_epoch_seconds;
    const long long to = range.to_epoch_seconds;
    const int to_set = to > 0 ? 1 : 0;
    const int slug_set = range.slug.empty() ? 0 : 1;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // suspicious / bot / tampering over tracking_event (bot and tampering
        // through an indexed EXISTS on fingerprint_signal); regeneration
        // attempts over fingerprint_regeneration_event. All range- (and slug-)
        // bounded.
        {
            std::string slug = range.slug;
            long long from_b = from;
            long long to_b = to;
            int to_set_b = to_set;
            int slug_set_b = slug_set;
            long long susp = 0;
            long long bot = 0;
            long long tamper = 0;
            session_
                << "SELECT "
                   "COUNT(CASE WHEN risk_level <> 'low' THEN 1 END) AS susp, "
                   "COUNT(CASE WHEN EXISTS (SELECT 1 FROM fingerprint_signal "
                   "fs WHERE fs.fingerprint_id = te.fingerprint_id "
                   "AND fs.signal_name = 'bot' "
                   "AND fs.signal_value_bounded = '1') THEN 1 END) AS bot, "
                   "COUNT(CASE WHEN EXISTS (SELECT 1 FROM fingerprint_signal "
                   "fs WHERE fs.fingerprint_id = te.fingerprint_id "
                   "AND fs.signal_name = 'tampering' "
                   "AND fs.signal_value_bounded = '1') THEN 1 END) AS tamper "
                   "FROM tracking_event te "
                   "WHERE te.occurred_at >= :from "
                   "AND (:to_set = 0 OR te.occurred_at < :to) "
                   "AND (:slug_set = 0 OR te.slug = :slug)",
                soci::use(from_b, "from"), soci::use(to_set_b, "to_set"),
                soci::use(to_b, "to"), soci::use(slug_set_b, "slug_set"),
                soci::use(slug, "slug"), soci::into(susp), soci::into(bot),
                soci::into(tamper);
            out->suspicious_events =
                static_cast<std::uint64_t>(susp < 0 ? 0 : susp);
            out->bot_events = static_cast<std::uint64_t>(bot < 0 ? 0 : bot);
            out->tampering_events =
                static_cast<std::uint64_t>(tamper < 0 ? 0 : tamper);
        }
        {
            // Regeneration attempts are counted GLOBALLY (time-window only),
            // never per slug, BY DESIGN: fingerprint_regeneration_event has no
            // slug column (regeneration is a property of a fingerprint's
            // history, not of any one short link), and no caller passes a slug
            // for this figure. A slug-scoped regeneration count would require a
            // join that is intentionally not built here.
            long long from_b = from;
            long long to_b = to;
            int to_set_b = to_set;
            long long regen = 0;
            session_ << "SELECT COUNT(*) FROM fingerprint_regeneration_event "
                        "WHERE occurred_at >= :from "
                        "AND (:to_set = 0 OR occurred_at < :to)",
                soci::use(from_b, "from"), soci::use(to_set_b, "to_set"),
                soci::use(to_b, "to"), soci::into(regen);
            out->fingerprint_regeneration_attempts =
                static_cast<std::uint64_t>(regen < 0 ? 0 : regen);
        }
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlTrackingEventRepository::SuspiciousSeries(
    const AnalyticsRange& range,
    AnalyticsBucket bucket,
    std::vector<AnalyticsSeriesPoint>* out,
    std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    out->clear();
    long long width = 86400;
    switch (bucket) {
        case AnalyticsBucket::hour:
            width = 3600;
            break;
        case AnalyticsBucket::day:
            width = 86400;
            break;
        case AnalyticsBucket::week:
            width = 604800;
            break;
    }
    const long long from = range.from_epoch_seconds;
    const long long to = range.to_epoch_seconds;
    const int to_set = to > 0 ? 1 : 0;
    const int slug_set = range.slug.empty() ? 0 : 1;
    std::string slug = range.slug;
    long long from_b = from;
    long long to_b = to;
    int to_set_b = to_set;
    int slug_set_b = slug_set;
    long long width_b = width;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // UTC epoch-aligned bucket via integer floor division (portable across
        // SQLite/PostgreSQL). Only non-empty buckets are returned (the service
        // zero-fills across the range as it does for the redirect series). The
        // bucket/COUNT columns are computed (no declared type), so they are
        // read through explicit typed `into` binds — a dynamic
        // `soci::row::get<>` would throw `std::bad_cast` on an expression
        // column. CAST pins the bucket to an integer for the bind.
        long long b = 0;
        long long c = 0;
        soci::statement st =
            (session_.prepare << "SELECT CAST((occurred_at / :width) * :width "
                                 "AS INTEGER) AS b, "
                                 "COUNT(*) AS c FROM tracking_event "
                                 "WHERE risk_level <> 'low' "
                                 "AND occurred_at >= :from "
                                 "AND (:to_set = 0 OR occurred_at < :to) "
                                 "AND (:slug_set = 0 OR slug = :slug) "
                                 "GROUP BY b ORDER BY b ASC",
             soci::use(width_b, "width"),
             soci::use(from_b, "from"),
             soci::use(to_set_b, "to_set"),
             soci::use(to_b, "to"),
             soci::use(slug_set_b, "slug_set"),
             soci::use(slug, "slug"),
             soci::into(b),
             soci::into(c));
        st.execute(false);
        while (st.fetch()) {
            AnalyticsSeriesPoint point;
            point.bucket_start_epoch_seconds = b;
            point.count = static_cast<std::uint64_t>(c < 0 ? 0 : c);
            out->push_back(point);
        }
        return true;
    } catch (const std::exception& ex) {
        if (error != nullptr) {
            *error = ex.what();
        }
        return false;
    }
}

bool SqlTrackingEventRepository::LinkVisitors(const AnalyticsRange& range,
                                              std::size_t offset,
                                              std::size_t limit,
                                              VisitorPage* out,
                                              std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "invalid argument";
        }
        return false;
    }
    out->items.clear();
    out->total = 0;
    if (range.slug.empty()) {
        return true;
    }
    const long long from = range.from_epoch_seconds;
    const long long to = range.to_epoch_seconds;
    const int to_set = to > 0 ? 1 : 0;
    // Internal upper clamp to the same maximum the ArgSpec enforces
    // (analytics.link_visitors `limit.max = 500`, validated by the registry
    // before this runs). Defense in depth (close-review L2): the repository is
    // safe even if ever called without the ArgSpec gate. `0` keeps the page
    // default of 50.
    constexpr std::uint64_t k_max_link_visitors_limit = 500;
    const std::uint64_t clamped_limit = limit == 0
        ? 50
        : std::min<std::uint64_t>(limit, k_max_link_visitors_limit);
    const int lim = static_cast<int>(clamped_limit);
    const int off = static_cast<int>(offset);
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        // total = distinct visitors seen on the slug in range.
        {
            std::string slug = range.slug;
            long long from_b = from;
            long long to_b = to;
            int to_set_b = to_set;
            long long total = 0;
            session_ << "SELECT COUNT(DISTINCT visitor_profile_id) "
                        "FROM tracking_event "
                        "WHERE slug = :slug AND visitor_profile_id IS NOT NULL "
                        "AND occurred_at >= :from "
                        "AND (:to_set = 0 OR occurred_at < :to)",
                soci::use(slug, "slug"), soci::use(from_b, "from"),
                soci::use(to_set_b, "to_set"), soci::use(to_b, "to"),
                soci::into(total);
            out->total = static_cast<std::uint64_t>(total < 0 ? 0 : total);
        }
        // One page: per-visitor aggregates on the link + the visitor's current
        // risk level (LEFT JOIN so a visitor row that has not been written yet
        // still lists). Grouped by the surrogate id; never a hash (T-168).
        std::string slug = range.slug;
        long long from_b = from;
        long long to_b = to;
        int to_set_b = to_set;
        // The aggregate columns (MIN/MAX/COUNT) carry no declared type, so they
        // are read through explicit typed `into` binds — a dynamic
        // `soci::row::get<long long>` would throw `std::bad_cast` on them.
        // `risk_level` comes from a LEFT JOIN and may be NULL (visitor row not
        // yet written), so it carries an indicator and degrades to "low".
        std::string vid;
        long long first_seen = 0;
        long long last_seen = 0;
        long long redirects = 0;
        std::string risk_level;
        soci::indicator risk_ind = soci::i_ok;
        soci::statement st =
            (session_.prepare << "SELECT te.visitor_profile_id AS vid, "
                                 "MIN(te.occurred_at) AS first_seen, "
                                 "MAX(te.occurred_at) AS last_seen, "
                                 "COUNT(*) AS redirects, "
                                 "MAX(vp.current_risk_level) AS risk_level "
                                 "FROM tracking_event te "
                                 "LEFT JOIN visitor_profile vp "
                                 "ON vp.id = te.visitor_profile_id "
                                 "WHERE te.slug = :slug "
                                 "AND te.visitor_profile_id IS NOT NULL "
                                 "AND te.occurred_at >= :from "
                                 "AND (:to_set = 0 OR te.occurred_at < :to) "
                                 "GROUP BY te.visitor_profile_id "
                                 "ORDER BY MAX(te.occurred_at) DESC, "
                                 "te.visitor_profile_id DESC "
                                 "LIMIT :limit OFFSET :offset",
             soci::use(slug, "slug"),
             soci::use(from_b, "from"),
             soci::use(to_set_b, "to_set"),
             soci::use(to_b, "to"),
             soci::use(lim, "limit"),
             soci::use(off, "offset"),
             soci::into(vid),
             soci::into(first_seen),
             soci::into(last_seen),
             soci::into(redirects),
             soci::into(risk_level, risk_ind));
        st.execute(false);
        while (st.fetch()) {
            VisitorSummary s;
            s.visitor_id = vid;
            s.first_seen_at = first_seen;
            s.last_seen_at = last_seen;
            s.redirect_count =
                static_cast<std::uint64_t>(redirects < 0 ? 0 : redirects);
            s.risk_level = (risk_ind == soci::i_ok && !risk_level.empty())
                ? risk_level
                : "low";
            out->items.push_back(std::move(s));
        }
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
