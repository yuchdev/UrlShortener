#pragma once

namespace soci
{
class session;
}

namespace url_shortener
{
namespace storage
{
namespace sql
{

/**
 * @brief The single owner of the `007_admin_identity` DDL — the one component
 * that creates the six identity/tracking tables at admin runtime composition
 * (ADR 0004 §12, Task 05.0; threat model T-175).
 *
 * SQLite has no file-based migration runner (the admin auth/audit stores
 * self-bootstrap), so the whole `007` schema is applied by this one owner,
 * invoked **once** before any identity repository serves traffic — the four
 * identity repositories do **not** each bootstrap. The DDL mirrors the
 * normative `src/storage/sql/migrations/007_admin_identity.sql` reference file
 * (which must stay in sync) and the PostgreSQL `007_admin_identity.up.sql`
 * runner migration, exactly as `SqlAdminAuditRepository::Bootstrap` mirrors
 * `006_admin_audit_log`.
 *
 * All DDL is idempotent (`CREATE TABLE/INDEX IF NOT EXISTS`) so a re-run is a
 * no-op, and it is applied **atomically** in a single transaction so a partial
 * failure rolls back rather than leaving a half-created schema that Task 06.0
 * would write into.
 */
class SqlIdentitySchema
{
public:
    /**
     * @brief Creates the six identity/tracking tables and their ADR §12 indexes
     * on @p session, idempotently and atomically.
     *
     * Chooses the epoch-seconds column type per dialect (`INTEGER` on SQLite,
     * `BIGINT` on PostgreSQL) so the stored timestamps match the `std::int64_t`
     * the records carry. Wraps every statement in one `soci::transaction`: on a
     * mid-DDL failure the transaction is rolled back and the exception
     * propagates, so the caller (admin composition, a startup path where
     * throwing on an unrecoverable wiring failure is the convention) fails fast
     * with no partial schema.
     *
     * @param session An open SOCI session to the identity store (the admin
     * SQLite file, or the PostgreSQL connection). Borrowed for the call only.
     * @param is_postgres `true` to emit PostgreSQL column types; `false` for
     * SQLite.
     * @throws soci::soci_error (or another `std::exception`) on a DDL failure,
     * after the transaction has rolled back.
     */
    static void Bootstrap(soci::session& session, bool is_postgres);
};

}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
