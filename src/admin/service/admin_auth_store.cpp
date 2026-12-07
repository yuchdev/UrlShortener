#include "url_shortener/admin/service/admin_auth_store.hpp"

#include <ctime>
#include <filesystem>
#include <system_error>
#include <vector>

#include <soci/session.h>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#ifndef _WIN32
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif

namespace url_shortener::admin
{

namespace
{

namespace fs = std::filesystem;

///< Canonical auth-tables migration (version 1), byte-equivalent to
///< `src/storage/sql/migrations/005_auth_tables.sql`. Split into individual
///< statements so SOCI executes them one at a time. Applied at most once,
///< gated by the `schema_migrations` version table - never inline, never
///< drifting (threat model subtask-02 review item 2).
const std::vector<std::string>& auth_tables_migration_v1()
{
    static const std::vector<std::string> statements = {
        "CREATE TABLE IF NOT EXISTS app_users ("
        "id TEXT PRIMARY KEY,"
        "username TEXT NOT NULL UNIQUE,"
        "password_hash TEXT NOT NULL,"
        "control_set TEXT NOT NULL CHECK (control_set IN ('admin', 'user')),"
        "is_active INTEGER NOT NULL DEFAULT 1,"
        "created_at INTEGER NOT NULL,"
        "updated_at INTEGER NOT NULL,"
        "last_login_at INTEGER NULL)",
        "CREATE UNIQUE INDEX IF NOT EXISTS idx_app_users_username "
        "ON app_users(username)",
        "CREATE INDEX IF NOT EXISTS idx_app_users_control_set "
        "ON app_users(control_set)",
        "CREATE TABLE IF NOT EXISTS auth_sessions ("
        "id TEXT PRIMARY KEY,"
        "user_id TEXT NOT NULL,"
        "client_id TEXT NULL,"
        "token_hash TEXT NOT NULL UNIQUE,"
        "created_at INTEGER NOT NULL,"
        "expires_at INTEGER NOT NULL,"
        "revoked_at INTEGER NULL,"
        "last_used_at INTEGER NULL)",
        "CREATE UNIQUE INDEX IF NOT EXISTS idx_auth_sessions_token_hash "
        "ON auth_sessions(token_hash)",
        "CREATE INDEX IF NOT EXISTS idx_auth_sessions_user_id "
        "ON auth_sessions(user_id)",
        "CREATE TABLE IF NOT EXISTS service_clients ("
        "id TEXT PRIMARY KEY,"
        "client_id TEXT NOT NULL UNIQUE,"
        "client_secret_hash TEXT NULL,"
        "allowed_scopes TEXT NOT NULL,"
        "is_active INTEGER NOT NULL DEFAULT 1,"
        "created_at INTEGER NOT NULL,"
        "updated_at INTEGER NOT NULL,"
        "last_used_at INTEGER NULL)",
        "CREATE UNIQUE INDEX IF NOT EXISTS idx_service_clients_client_id "
        "ON service_clients(client_id)",
        "CREATE TABLE IF NOT EXISTS auth_audit_log ("
        "id TEXT PRIMARY KEY,"
        "client_id TEXT NULL,"
        "username TEXT NULL,"
        "user_id TEXT NULL,"
        "action TEXT NOT NULL,"
        "result TEXT NOT NULL,"
        "reason TEXT NULL,"
        "created_at INTEGER NOT NULL)",
        "CREATE INDEX IF NOT EXISTS idx_auth_audit_log_created_at "
        "ON auth_audit_log(created_at)"};
    return statements;
}

/**
 * @brief Highest applied migration version in the store (0 when none).
 * @param db The open session.
 * @return The current schema version.
 */
int current_schema_version(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS schema_migrations ("
          "version INTEGER PRIMARY KEY, applied_at INTEGER NOT NULL)";
    int version = 0;
    soci::indicator ind = soci::i_null;
    db << "SELECT MAX(version) FROM schema_migrations",
        soci::into(version, ind);
    return ind == soci::i_ok ? version : 0;
}

/**
 * @brief Whether a table exists in the SQLite schema.
 * @param db The open session.
 * @param name The table name.
 * @return `true` when the table is present.
 */
bool table_exists(soci::session& db, const std::string& name)
{
    int count = 0;
    db << "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name=:n",
        soci::use(name, "n"), soci::into(count);
    return count > 0;
}

/**
 * @brief Applies every pending versioned migration, each inside a transaction
 * that also records its version (no partial apply).
 *
 * Refuses to silently adopt a pre-existing auth schema that carries no
 * `schema_migrations` row (e.g. a DB created by the retired inline stopgap,
 * which drifts from `005_auth_tables.sql`): recording v1 over it would leave the
 * `control_set` CHECK and secondary indexes missing. Such a store must be
 * recreated (threat model subtask-05 review #10).
 * @param db The open session.
 * @throws AdminAuthStoreError when auth tables exist without migration metadata.
 */
void run_migrations(soci::session& db)
{
    const int applied = current_schema_version(db);
    if (applied < 1) {
        if (table_exists(db, "app_users")) {
            throw AdminAuthStoreError(
                "admin auth store has a pre-existing schema with no migration "
                "metadata; refusing to adopt it (recreate the store)");
        }
        soci::transaction tx(db);
        for (const std::string& statement : auth_tables_migration_v1()) {
            db << statement;
        }
        const long long now = static_cast<long long>(std::time(nullptr));
        db << "INSERT INTO schema_migrations (version, applied_at) "
              "VALUES (1, :applied_at)",
            soci::use(now, "applied_at");
        tx.commit();
    }
}

/**
 * @brief chmod a file to 0600 if it exists and is not a symlink. No-op on
 * Windows or when the file is absent.
 * @param path The file path.
 */
void chmod_0600(const std::string& path)
{
#ifndef _WIN32
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(path, ec)) || ec) {
        return;
    }
    if (fs::is_symlink(fs::symlink_status(path, ec)) && !ec) {
        return;  // never chmod through a symlink
    }
    fs::permissions(path,
                    fs::perms::owner_read | fs::perms::owner_write,
                    fs::perm_options::replace,
                    ec);
    (void)ec;
#else
    (void)path;
#endif
}

#ifndef _WIN32
/**
 * @brief Whether a path is a symlink (does not follow it).
 * @param path The path.
 * @return `true` when @p path is a symbolic link.
 */
bool is_symlink_path(const std::string& path)
{
    std::error_code ec;
    const bool link = fs::is_symlink(fs::symlink_status(path, ec));
    return !ec && link;
}

/**
 * @brief Whether a file/dir grants any group or other permission bit.
 * @param path The path (not followed through a symlink).
 * @return `true` when any of g/o rwx bits are set, `false` otherwise (or on
 * stat failure, treated as not-too-open).
 */
bool mode_group_or_other_accessible(const std::string& path)
{
    struct stat st
    {
    };
    if (::lstat(path.c_str(), &st) != 0) {
        return false;
    }
    return (st.st_mode
            & (S_IRWXG | S_IRWXO))
        != 0;
}
#endif

}  // namespace

std::string AdminAuthStore::resolveDbPath(const std::string& data_dir)
{
    if (data_dir.empty()) {
        throw AdminAuthStoreError(
            "admin data directory is not configured; set --admin-data-dir "
            "(no CWD-relative default is used for the admin auth store)");
    }
    return (fs::path(data_dir) / "admin_auth.db").string();
}

AdminAuthStore::AdminAuthStore(const std::string& data_dir)
{
    path_ = resolveDbPath(data_dir);

    std::error_code ec;

#ifndef _WIN32
    // Refuse a symlinked data dir before creating/using it (TOCTOU/CWE-59).
    if (is_symlink_path(data_dir)) {
        throw AdminAuthStoreError(
            "admin data directory is a symlink; refusing to use it");
    }
#endif

    fs::create_directories(data_dir, ec);
    if (ec) {
        throw AdminAuthStoreError("admin data directory cannot be created");
    }

#ifndef _WIN32
    // The data dir holds password hashes, session token hashes and the audit
    // log: restrict it to 0700 (owner-only) so a sibling local user cannot
    // list/read it (threat model subtask-05 review #3).
    fs::permissions(data_dir,
                    fs::perms::owner_all,
                    fs::perm_options::replace,
                    ec);
    (void)ec;

    // Refuse a symlinked DB target (never let SQLite follow it, CWE-59).
    if (is_symlink_path(path_)) {
        throw AdminAuthStoreError(
            "admin auth store path is a symlink; refusing to open it");
    }

    const bool pre_existed = fs::exists(path_, ec) && !ec;
    if (pre_existed) {
        // Refuse-by-default: a pre-existing DB that is group/world-accessible
        // must not be silently used (it holds secrets); the operator must fix
        // its mode (threat model subtask-05 review #4).
        if (mode_group_or_other_accessible(path_)) {
            throw AdminAuthStoreError(
                "admin auth store file is group/world-accessible; refusing to "
                "open it (tighten it to 0600)");
        }
    }
    else {
        // Pre-create the DB file 0600 with an exclusive, no-follow open BEFORE
        // SQLite opens it, closing the umask window where a local user could
        // read the freshly created (and migrated) DB (threat model review #3).
        const int fd = ::open(path_.c_str(),
                              O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW,
                              S_IRUSR | S_IWUSR);
        if (fd < 0) {
            throw AdminAuthStoreError("admin auth store file cannot be created");
        }
        ::close(fd);
    }
#else
    const bool pre_existed = fs::exists(path_, ec) && !ec;
    (void)pre_existed;
#endif

    try {
        session_ = std::make_unique<soci::session>(soci::sqlite3, path_);
        *session_ << "PRAGMA busy_timeout = 5000;";
        run_migrations(*session_);
    }
    catch (const AdminAuthStoreError&) {
        throw;  // already a value-free message (e.g. drift refusal)
    }
    catch (const std::exception&) {
        // Value-free: never surface the SOCI message (it can echo the path).
        throw AdminAuthStoreError("admin auth store cannot be opened");
    }

    // Re-assert 0600 on the main file and its journal siblings after the open +
    // first write created them (the siblings do not exist at construction time
    // under rollback-journal mode); best-effort, never a symlink follow.
    chmod_0600(path_);
    chmod_0600(path_ + "-wal");
    chmod_0600(path_ + "-shm");
    chmod_0600(path_ + "-journal");
}

soci::session& AdminAuthStore::session()
{
    return *session_;
}

const std::string& AdminAuthStore::path() const
{
    return path_;
}

}  // namespace url_shortener::admin
