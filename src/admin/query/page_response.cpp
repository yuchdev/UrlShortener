#include "url_shortener/admin/query/page_response.hpp"

namespace url_shortener
{
namespace admin
{

std::string PageResponse::serialize() const
{
    // items_json is embedded verbatim (never re-encoded); the three counts are
    // plain JSON integers. Field order is fixed by the wire contract.
    std::string out = "{\"items\":";
    out += items_json;
    out += ",\"total\":";
    out += std::to_string(total);
    out += ",\"page\":";
    out += std::to_string(page);
    out += ",\"page_size\":";
    out += std::to_string(page_size);
    if (truncated.has_value()) {
        out += ",\"truncated\":";
        out += *truncated ? "true" : "false";
    }
    if (tracking_available.has_value()) {
        out += ",\"tracking\":{\"available\":";
        out += *tracking_available ? "true" : "false";
        out += "}";
    }
    out += "}";
    return out;
}

}  // namespace admin
}  // namespace url_shortener
