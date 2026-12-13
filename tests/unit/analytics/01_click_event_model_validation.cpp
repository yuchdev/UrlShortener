#define BOOST_TEST_MODULE ClickEventModelValidation
#include <cstdint>

#include <boost/test/unit_test.hpp>
#include "url_shortener/analytics/click_event.hpp"
using namespace url_shortener::analytics;
BOOST_AUTO_TEST_CASE(valid_event){ClickEvent e; e.event_id="evt-1"; e.occurred_at=std::chrono::system_clock::now(); e.slug="s"; e.domain="d"; e.status_code=302; BOOST_TEST(e.Validate());}
BOOST_AUTO_TEST_CASE(empty_event_id_rejected){ClickEvent e; e.occurred_at=std::chrono::system_clock::now(); e.slug="s"; e.domain="d"; e.status_code=302; BOOST_TEST(!e.Validate());}
BOOST_AUTO_TEST_CASE(epoch_timestamp_rejected){ClickEvent e; e.event_id="evt-1"; e.slug="s"; e.domain="d"; e.status_code=302; BOOST_TEST(!e.Validate());}
BOOST_AUTO_TEST_CASE(empty_slug_rejected){ClickEvent e; e.event_id="evt-1"; e.occurred_at=std::chrono::system_clock::now(); e.domain="d"; e.status_code=302; BOOST_TEST(!e.Validate());}
BOOST_AUTO_TEST_CASE(empty_domain_rejected){ClickEvent e; e.event_id="evt-1"; e.occurred_at=std::chrono::system_clock::now(); e.slug="s"; e.status_code=302; BOOST_TEST(!e.Validate());}
BOOST_AUTO_TEST_CASE(invalid_status_rejected){ClickEvent e; e.event_id="evt-1"; e.occurred_at=std::chrono::system_clock::now(); e.slug="s"; e.domain="d"; e.status_code=200; BOOST_TEST(!e.Validate());}

/**
 * [Unit][Analytics] Status classification preserves redirect boundaries.
 *
 * Scenario: Validate an otherwise complete event with boundary status codes.
 * Boundaries: All 3xx codes, including unnamed 399, plus 404 and 410 are valid;
 *   adjacent classes and unknown codes are rejected.
 * On failure: Check status-class selection and the explicit 404/410 exceptions.
 */
BOOST_AUTO_TEST_CASE(status_class_boundaries)
{
    ClickEvent event;
    event.event_id = "evt-boundary";
    event.occurred_at = Timestamp{std::chrono::seconds{1}};
    event.slug = "slug";
    event.domain = "sho.rt";

    for (const std::uint16_t code : {300, 399, 404, 410}) {
        BOOST_TEST_CONTEXT("status_code=" << code)
        {
            event.status_code = code;
            AnalyticsError error;
            BOOST_TEST(event.Validate(&error));
            BOOST_TEST(error.code == AnalyticsErrorCode::none);
        }
    }

    for (const std::uint16_t code : {0, 299, 400, 409, 411, 500, 65535}) {
        BOOST_TEST_CONTEXT("status_code=" << code)
        {
            event.status_code = code;
            AnalyticsError error;
            BOOST_TEST(!event.Validate(&error));
            BOOST_TEST(error.code == AnalyticsErrorCode::validation);
        }
    }
}
