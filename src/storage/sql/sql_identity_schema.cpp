#include <string>

#include "url_shortener/storage/sql/sql_identity_schema.hpp"

#include <soci/soci.h>

namespace url_shortener
{
namespace storage
{
namespace sql
{

namespace
{

/**
 * @brief Idempotently adds @p column to @p table when it is not already present
 * (migration 008's `ALTER TABLE ... ADD COLUMN`).
 *
 * SQLite has no portable `ADD COLUMN IF NOT EXISTS`, so existence is probed
 * through the dialect's catalog first and the `ALTER` is issued only when the
 * column is missing. Runs inside the caller's transaction and never throws for
 * a column that already exists (so a re-run is a clean no-op on a fresh or an
 * already-migrated database alike).
 * @param session The open identity-store session (used under the caller's
 * lock).
 * @param is_postgres `true` for the PostgreSQL dialect, `false` for SQLite.
 * @param table The table to extend (a fixed internal literal, never client
 * text).
 * @param column The column name to add (a fixed internal literal).
 * @param definition The column type/constraint fragment (a fixed internal
 * literal, e.g. `TEXT NOT NULL DEFAULT ''`).
 */
void add_column_if_missing(soci::session& session,
                           bool is_postgres,
                           const std::string& table,
                           const std::string& column,
                           const std::string& definition)
{
    long long present = 0;
    if (is_postgres) {
        session << "SELECT COUNT(*) FROM information_schema.columns "
                   "WHERE table_name = :t AND column_name = :c",
            soci::use(table, "t"), soci::use(column, "c"), soci::into(present);
    }
    else {
        session << "SELECT COUNT(*) FROM pragma_table_info(:t) WHERE name = :c",
            soci::use(table, "t"), soci::use(column, "c"), soci::into(present);
    }
    if (present == 0) {
        session << "ALTER TABLE " + table + " ADD COLUMN " + column + " "
                + definition + ";";
    }
}

}  // namespace

void SqlIdentitySchema::Bootstrap(soci::session& session, bool is_postgres)
{
    // Epoch-seconds column type per dialect (matches std::int64_t timestamps).
    const std::string ts = is_postgres ? "BIGINT" : "INTEGER";
    const std::string conf = is_postgres ? "DOUBLE PRECISION" : "REAL";

    // One transaction for the whole migration: a mid-DDL failure rolls back so
    // no partial schema is ever left behind (T-175). Idempotent CREATE ... IF
    // NOT EXISTS means a re-run is a clean no-op.
    soci::transaction tx(session);

    session << "CREATE TABLE IF NOT EXISTS visitor_profile ("
               "id TEXT PRIMARY KEY,"
               "primary_fingerprint_id TEXT,"
               "first_seen_at " + ts + " NOT NULL DEFAULT 0,"
               "last_seen_at " + ts + " NOT NULL DEFAULT 0,"
               "redirect_count " + ts + " NOT NULL DEFAULT 0,"
               "known_fingerprint_count " + ts + " NOT NULL DEFAULT 0,"
               "known_ip_count " + ts + " NOT NULL DEFAULT 0,"
               "regeneration_attempt_count " + ts + " NOT NULL DEFAULT 0,"
               "current_risk_score INTEGER NOT NULL DEFAULT 0,"
               "current_risk_level TEXT NOT NULL DEFAULT 'low'"
               ");";
    session << "CREATE INDEX IF NOT EXISTS idx_visitor_profile_last_seen "
               "ON visitor_profile(last_seen_at);";
    session << "CREATE INDEX IF NOT EXISTS idx_visitor_profile_risk_last_seen "
               "ON visitor_profile(current_risk_level, last_seen_at);";

    session << "CREATE TABLE IF NOT EXISTS fingerprint ("
               "id TEXT PRIMARY KEY,"
               "visitor_profile_id TEXT,"
               "provider TEXT NOT NULL DEFAULT '',"
               "fingerprint_hash TEXT NOT NULL,"
               "visitor_id_hash TEXT NOT NULL DEFAULT '',"
               "confidence " + conf + " NOT NULL DEFAULT 0,"
               "first_seen_at " + ts + " NOT NULL DEFAULT 0,"
               "last_seen_at " + ts + " NOT NULL DEFAULT 0,"
               "redirect_count " + ts + " NOT NULL DEFAULT 0,"
               "current_risk_score INTEGER NOT NULL DEFAULT 0,"
               "current_risk_level TEXT NOT NULL DEFAULT 'low',"
               // Migration 008: a compact comma-separated list of the fixed 16
               // snake_case RiskReason codes, written only by Task 06.0's
               // tracking pipeline (never a client field, T-180).
               "current_risk_reasons TEXT NOT NULL DEFAULT ''"
               ");";
    session << "CREATE UNIQUE INDEX IF NOT EXISTS idx_fingerprint_hash "
               "ON fingerprint(fingerprint_hash);";
    session << "CREATE INDEX IF NOT EXISTS idx_fingerprint_visitor "
               "ON fingerprint(visitor_profile_id);";
    // Migration 008: ALTER an already-bootstrapped database that predates the
    // reasons column (the CREATE above handles a fresh one; this handles an
    // existing one). Idempotent on both a fresh and a migrated database.
    add_column_if_missing(session,
                          is_postgres,
                          "fingerprint",
                          "current_risk_reasons",
                          "TEXT NOT NULL DEFAULT ''");

    session << "CREATE TABLE IF NOT EXISTS fingerprint_signal ("
               "id TEXT PRIMARY KEY,"
               "fingerprint_id TEXT NOT NULL,"
               "signal_name TEXT NOT NULL,"
               "signal_value_bounded TEXT NOT NULL DEFAULT '',"
               "created_at " + ts + " NOT NULL DEFAULT 0"
               ");";
    session << "CREATE INDEX IF NOT EXISTS idx_fingerprint_signal_fingerprint "
               "ON fingerprint_signal(fingerprint_id);";

    session << "CREATE TABLE IF NOT EXISTS fingerprint_regeneration_event ("
               "id TEXT PRIMARY KEY,"
               "visitor_profile_id TEXT NOT NULL,"
               "fingerprint_id TEXT,"
               "occurred_at " + ts + " NOT NULL DEFAULT 0"
               ");";
    session
        << "CREATE INDEX IF NOT EXISTS idx_fingerprint_regen_visitor_occurred "
           "ON fingerprint_regeneration_event(visitor_profile_id, "
           "occurred_at);";

    session << "CREATE TABLE IF NOT EXISTS ip_address ("
               "id TEXT PRIMARY KEY,"
               "ip_hash TEXT NOT NULL,"
               "ip_coarse TEXT NOT NULL DEFAULT '',"
               "first_seen_at " + ts + " NOT NULL DEFAULT 0,"
               "last_seen_at " + ts + " NOT NULL DEFAULT 0,"
               "redirect_count " + ts + " NOT NULL DEFAULT 0,"
               "current_risk_score INTEGER NOT NULL DEFAULT 0,"
               "current_risk_level TEXT NOT NULL DEFAULT 'low'"
               ");";
    session << "CREATE UNIQUE INDEX IF NOT EXISTS idx_ip_address_hash "
               "ON ip_address(ip_hash);";
    session << "CREATE INDEX IF NOT EXISTS idx_ip_address_last_seen "
               "ON ip_address(last_seen_at);";

    session << "CREATE TABLE IF NOT EXISTS tracking_event ("
               "id TEXT PRIMARY KEY,"
               "slug TEXT NOT NULL DEFAULT '',"
               "link_id TEXT NOT NULL DEFAULT '',"
               "visitor_profile_id TEXT,"
               "fingerprint_id TEXT,"
               "ip_id TEXT,"
               "risk_score INTEGER NOT NULL DEFAULT 0,"
               "risk_level TEXT NOT NULL DEFAULT 'low',"
               "referrer_bounded TEXT NOT NULL DEFAULT '',"
               "occurred_at " + ts + " NOT NULL DEFAULT 0"
               ");";
    session << "CREATE INDEX IF NOT EXISTS idx_tracking_event_slug_occurred "
               "ON tracking_event(slug, occurred_at);";
    session << "CREATE INDEX IF NOT EXISTS idx_tracking_event_visitor_occurred "
               "ON tracking_event(visitor_profile_id, occurred_at);";
    session << "CREATE INDEX IF NOT EXISTS "
               "idx_tracking_event_fingerprint_occurred "
               "ON tracking_event(fingerprint_id, occurred_at);";
    session << "CREATE INDEX IF NOT EXISTS idx_tracking_event_ip_occurred "
               "ON tracking_event(ip_id, occurred_at);";
    session << "CREATE INDEX IF NOT EXISTS idx_tracking_event_risk_occurred "
               "ON tracking_event(risk_level, occurred_at);";

    tx.commit();
}

}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
