#include "url_shortener/analytics/click_event.hpp"

#include "url_shortener/core/http_status.hpp"

namespace url_shortener::analytics {

bool ClickEvent::Validate(AnalyticsError* error) const
{
    namespace bhttp = boost::beast::http;
    const bool status_ok = bhttp::to_status_class(status_code) == bhttp::status_class::redirection
        || status_code == toUnsigned(bhttp::status::not_found) || status_code == toUnsigned(bhttp::status::gone);
    const bool time_ok = occurred_at != Timestamp{};
    if (event_id.empty() || !time_ok || slug.empty() || domain.empty() || !status_ok) {
        if (error) {
            error->code = AnalyticsErrorCode::validation;
            error->message = "Invalid click event";
        }
        return false;
    }
    return true;
}

} // namespace url_shortener::analytics
