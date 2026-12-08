#include "url_shortener/admin/query/sort_spec.hpp"

namespace url_shortener
{
namespace admin
{

const std::vector<std::string>& linkListSortFields()
{
    // Exactly the `link.list` `sort` enum (link_list_command.cpp), kept in sync
    // by construction so the admin wire allowlist never diverges from the
    // command's accepted values.
    static const std::vector<std::string> k_fields = {
        "created_at", "slug", "updated_at"};
    return k_fields;
}

bool isAllowedSortField(const std::vector<std::string>& allowlist,
                        std::string_view field)
{
    for (const std::string& allowed : allowlist) {
        if (allowed == field) {
            return true;
        }
    }
    return false;
}

}  // namespace admin
}  // namespace url_shortener
