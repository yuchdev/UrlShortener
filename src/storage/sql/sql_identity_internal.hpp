#pragma once

#include <string>

#include <soci/soci.h>

namespace url_shortener
{
namespace storage
{
namespace sql
{
namespace detail
{

/**
 * @brief Whether a SOCI DSN denotes a PostgreSQL backend (else SQLite).
 *
 * The one copy of the backend heuristic shared by every identity/tracking SQL
 * repository (previously duplicated verbatim in each TU). Behaviour is unchanged:
 * a `postgresql://`/`postgres://` scheme, or a libpq key/value DSN carrying
 * `host=` or `dbname=`, is PostgreSQL.
 * @param dsn The connection string passed to the repository constructor.
 * @return `true` when @p dsn denotes PostgreSQL; `false` (SQLite) otherwise.
 */
bool is_postgres_dsn(const std::string& dsn);

/**
 * @brief Reads a nullable TEXT column into a `std::string`, mapping SQL NULL to
 * the empty string.
 * @param r The materialized SOCI row.
 * @param name The column name to read.
 * @return The column value, or an empty string when the column is NULL.
 */
std::string get_text_or_empty(const soci::row& r, const char* name);

/**
 * @brief The SOCI null indicator for an optional surrogate id, where an empty
 * string means SQL NULL.
 * @param value The id value; an empty string denotes NULL.
 * @return `soci::i_null` when @p value is empty, else `soci::i_ok`.
 */
soci::indicator null_if_empty(const std::string& value);

}  // namespace detail
}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
