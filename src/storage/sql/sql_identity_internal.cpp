#include "sql_identity_internal.hpp"

namespace url_shortener
{
namespace storage
{
namespace sql
{
namespace detail
{

bool is_postgres_dsn(const std::string& dsn)
{
    return dsn.rfind("postgresql://", 0) == 0
        || dsn.rfind("postgres://", 0) == 0
        || dsn.find("host=") != std::string::npos
        || dsn.find("dbname=") != std::string::npos;
}

std::string get_text_or_empty(const soci::row& r, const char* name)
{
    if (r.get_indicator(name) == soci::i_null) {
        return std::string();
    }
    return r.get<std::string>(name);
}

soci::indicator null_if_empty(const std::string& value)
{
    return value.empty() ? soci::i_null : soci::i_ok;
}

}  // namespace detail
}  // namespace sql
}  // namespace storage
}  // namespace url_shortener
