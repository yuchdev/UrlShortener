#pragma once

#include <memory>
#include <stdexcept>
#include <string>

namespace soci
{
class session;
}

namespace url_shortener::admin
{

/**
 * @brief Thrown when the admin data directory is not configured or the admin
 * auth store cannot be opened/migrated (ADR 0004 §4/§12, threat model R16/R17).
 *
 * Carries a fixed, value-free message (never a secret or a DSN). Admin startup
 * and the `admin-create-first-admin` CLI fail fast on this rather than falling
 * back to a CWD-relative `admin_auth.db`.
 */
class AdminAuthStoreError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

/**
 * @brief The authoritative admin auth + audit SQLite store, resolved from the
 * configured admin data directory and schema-migrated with versioning
 * (ADR 0004 §4/§12).
 *
 * Replaces the previous stopgap that opened a CWD-relative `admin_auth.db` with
 * inline, drift-prone DDL (threat model subtask-02 review items 1-2). It:
 *  - resolves the DB path to `<data_dir>/admin_auth.db` - with **no**
 *    CWD-relative silent default: an empty data dir throws @ref
 *    AdminAuthStoreError;
 *  - opens one SOCI SQLite session and applies the **versioned** auth-tables
 *    migration (the canonical `005_auth_tables.sql` schema: the `control_set`
 *    CHECK, every secondary index, and `service_clients`) through an internal
 *    `schema_migrations` version table, so the schema never drifts and a
 *    migration runs at most once;
 *  - restricts a **newly created** DB file (and its `-wal`/`-shm`/`-journal`
 *    siblings) to `0600`, never widening an operator's pre-existing file.
 *
 * The `admin_audit_log` table is created by `SqlAdminAuditRepository` (opened
 * on the same path), following the self-bootstrapping repository convention.
 *
 * The first-admin CLI and the server both construct an `AdminAuthStore` from
 * the same `AdminConfig::data_dir`, so they resolve the identical store.
 *
 * Lifetime: owns the SOCI session; the `security/` repositories constructed
 * over
 * @ref session must not outlive this object.
 */
class AdminAuthStore
{
public:
    /**
     * @brief Resolves the admin DB path for a configured data directory.
     * @param data_dir The configured admin data directory
     * (`AdminConfig::data_dir`).
     * @return `<data_dir>/admin_auth.db`.
     * @throws AdminAuthStoreError when @p data_dir is empty (no CWD-relative
     * silent default).
     */
    static std::string resolveDbPath(const std::string& data_dir);

    /**
     * @brief Opens and migrates the admin auth store under @p data_dir.
     * @param data_dir The configured admin data directory; must be non-empty.
     * @throws AdminAuthStoreError when @p data_dir is empty, the directory
     * cannot be created, or opening/migrating the DB fails (message is
     * value-free).
     */
    explicit AdminAuthStore(const std::string& data_dir);

    /**
     * @brief The open SOCI session over the migrated admin auth store.
     * @return A reference valid for this object's lifetime.
     */
    soci::session& session();

    /**
     * @brief The resolved admin DB file path.
     * @return `<data_dir>/admin_auth.db`.
     */
    const std::string& path() const;

private:
    ///< Owned SOCI session over the SQLite admin store.
    std::unique_ptr<soci::session> session_;

    ///< Resolved `<data_dir>/admin_auth.db` path.
    std::string path_;
};

}  // namespace url_shortener::admin
