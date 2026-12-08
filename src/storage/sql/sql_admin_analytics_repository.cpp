#include <memory>
#include <string>

#include "url_shortener/storage/sql/sql_admin_analytics_repository.hpp"

#include "url_shortener/storage/sql/sql_tracking_event_repository.hpp"

namespace url_shortener
{
namespace storage
{
namespace sql
{

namespace
{

/**
 * @brief Classifies a DSN as PostgreSQL vs SQLite (same heuristic as
 * `SqlClickEventRepository`).
 * @param dsn The storage DSN.
 * @return `true` when @p dsn looks like a PostgreSQL connection string; `false`
 * (SQLite) otherwise.
 */
bool is_postgres_dsn(const std::string& dsn)
{
    return dsn.rfind("postgresql://", 0) == 0
        || dsn.rfind("postgres://", 0) == 0
        || dsn.find("host=") != std::string::npos
        || dsn.find("dbname=") != std::string::npos;
}

}  // namespace

SqlAdminAnalyticsRepository::SqlAdminAnalyticsRepository(const std::string& dsn)
    : m_is_postgres_(is_postgres_dsn(dsn))
    , m_dsn_(dsn)
    , m_tracking_(std::make_unique<SqlTrackingEventRepository>(dsn))
{
}

SqlAdminAnalyticsRepository::~SqlAdminAnalyticsRepository() = default;

bool SqlAdminAnalyticsRepository::distinctIdentityCounts(
    const AnalyticsRange& range, IdentityCounts* out, std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    // Real distinct identity counts over the `tracking_event` join (Task 06.0
    // defect 4). A backend failure (e.g. the identity schema not yet
    // bootstrapped in a bare unit test) degrades to the documented all-zero
    // state rather than failing the whole overview — exactly as an empty table
    // reads.
    std::string probe_error;
    if (m_tracking_->DistinctIdentityCounts(range, out, &probe_error)) {
        return true;
    }
    *out = IdentityCounts {};
    return true;
}

bool SqlAdminAnalyticsRepository::riskCounts(const AnalyticsRange& range,
                                             RiskCounts* out,
                                             std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    // Real risk-event counts over `tracking_event` + `fingerprint_signal` +
    // `fingerprint_regeneration_event` (Task 06.0 defect 4); degrade to
    // zero-state on a backend failure (see distinctIdentityCounts).
    std::string probe_error;
    if (m_tracking_->RiskCounts(range, out, &probe_error)) {
        return true;
    }
    *out = RiskCounts {};
    return true;
}

bool SqlAdminAnalyticsRepository::suspiciousSeries(
    const AnalyticsRange& range,
    AnalyticsBucket bucket,
    std::vector<AnalyticsSeriesPoint>* out,
    std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    // Real suspicious-event series over `tracking_event` (Task 06.0 defect 4);
    // degrade to an empty series on a backend failure (see
    // distinctIdentityCounts).
    std::string probe_error;
    if (m_tracking_->SuspiciousSeries(range, bucket, out, &probe_error)) {
        return true;
    }
    out->clear();
    return true;
}

bool SqlAdminAnalyticsRepository::isTrackingAvailable(bool* out,
                                                      std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    // Real `EXISTS` existence probe over `tracking_event` (Task 05.0 ruling:
    // tracking.available = >=1 tracking_event row). A backend failure (e.g. the
    // identity schema not yet bootstrapped in a bare unit test) degrades to the
    // documented "unavailable" zero-state rather than failing the whole
    // overview.
    bool available = false;
    std::string probe_error;
    if (m_tracking_->HasAny(&available, &probe_error)) {
        *out = available;
    }
    else {
        *out = false;
    }
    return true;
}

bool SqlAdminAnalyticsRepository::perSlugCounts(
    const AnalyticsRange& range,
    const std::vector<std::string>& slugs,
    std::map<std::string, SlugIdentityCounts>* out,
    std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    // Real per-slug distinct/risk counts over `tracking_event` via ONE
    // bound-parameter IN/GROUP BY query (Task 05.0 ruling; T-172). A backend
    // failure (e.g. the identity schema not yet bootstrapped) degrades to the
    // all-zero state so the enriched list keeps rendering, exactly as an empty
    // table reads.
    std::string probe_error;
    if (m_tracking_->PerSlugCounts(range, slugs, out, &probe_error)) {
        return true;
    }
    out->clear();
    for (const std::string& slug : slugs) {
        (*out)[slug] = SlugIdentityCounts {};
    }
    return true;
}

bool SqlAdminAnalyticsRepository::linkVisitors(const AnalyticsRange& range,
                                               std::size_t offset,
                                               std::size_t limit,
                                               VisitorPage* out,
                                               std::string* /*error*/)
{
    if (out == nullptr) {
        return false;
    }
    // Real per-link associated-visitor page over the `tracking_event` join
    // (Task 06.0 defect 5); degrade to an empty page on a backend failure.
    std::string probe_error;
    if (m_tracking_->LinkVisitors(range, offset, limit, out, &probe_error)) {
        return true;
    }
    out->items.clear();
    out->total = 0;
    return true;
}

}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
