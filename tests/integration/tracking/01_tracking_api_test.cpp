// tracking__01 - public tracking ingest handler contract (Task 06.0 subtask
// 03).
//
// Type: integration (the public RouteRegistry router + the ingest front end over
// a BoundedTrackingQueue; no database, no worker). Scenario: a well-formed POST
// validates and is accepted (enqueued) with a non-committal 204; validation
// failures (wrong Content-Type, oversize body, bad slug, unknown provider) are
// rejected with a generic 4xx that reflects no input and never enqueue; a POST
// carrying Sec-GPC/DNT gets the SAME 204 but is dropped before enqueue; with
// tracking off (null service) the routes are not registered and a tracking POST
// answers exactly like an unmatched route (404). The accepted response is
// byte-identical across accepted / GPC-dropped (no oracle). On failure first
// check: tracking_handlers.cpp and RouterBuilder's conditional route
// registration.

#define BOOST_TEST_MODULE tracking_api
#include <ctime>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include <url_shortener/core/config.hpp>
#include <url_shortener/http/router.hpp>
#include <url_shortener/http/router_builder.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

bhttp::request<bhttp::string_body> post(const std::string& target,
                                        const std::string& body,
                                        const std::string& content_type
                                        = "application/json")
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::post, target, 11};
    r.set(bhttp::field::host, "127.0.0.1");
    if (!content_type.empty()) {
        r.set(bhttp::field::content_type, content_type);
    }
    r.body() = body;
    r.prepare_payload();
    return r;
}

const char* k_valid_body =
    R"({"slug":"abc123","provider":"thumbmark","visitor_id":"fp-v","fingerprint":"fp-f"})";

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_api)

BOOST_AUTO_TEST_CASE(valid_post_is_accepted_and_enqueued)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto req = post("/api/v1/tracking/fingerprint", k_valid_body);
    const auto res = router.dispatch(req, config, false, std::nullopt);

    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(service.metrics().accepted.load() == 1u);
    BOOST_TEST(queue.get_stats().depth == 1u);
}

BOOST_AUTO_TEST_CASE(beacon_endpoint_accepts_and_enqueues)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto req = post("/api/v1/tracking/redirect-beacon", k_valid_body);
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(queue.get_stats().depth == 1u);
}

BOOST_AUTO_TEST_CASE(wrong_content_type_is_rejected_without_enqueue)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto req = post("/api/v1/tracking/fingerprint", k_valid_body, "text/plain");
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 415);
    BOOST_TEST(queue.get_stats().depth == 0u);
    BOOST_TEST(service.metrics().rejected.load() == 1u);
}

BOOST_AUTO_TEST_CASE(bad_slug_is_rejected_without_enqueue)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto req = post("/api/v1/tracking/fingerprint",
                    R"({"slug":"bad/slug!!","provider":"thumbmark"})");
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 400);
    BOOST_TEST(queue.get_stats().depth == 0u);
}

BOOST_AUTO_TEST_CASE(unknown_provider_is_rejected_without_enqueue)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto req = post("/api/v1/tracking/fingerprint",
                    R"({"slug":"abc123","provider":"evilprov"})");
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 400);
    BOOST_TEST(queue.get_stats().depth == 0u);
}

BOOST_AUTO_TEST_CASE(oversize_body_is_rejected_without_enqueue)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;
    config.fingerprint.tracking_max_body_bytes = 64;  // tighten for the test

    std::string big = R"({"slug":"abc123","provider":"thumbmark","x":")";
    big.append(200, 'a');
    big += "\"}";
    auto req = post("/api/v1/tracking/fingerprint", big);
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 413);
    BOOST_TEST(queue.get_stats().depth == 0u);
}

BOOST_AUTO_TEST_CASE(gpc_or_dnt_is_dropped_before_enqueue_same_response)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto gpc = post("/api/v1/tracking/fingerprint", k_valid_body);
    gpc.set("Sec-GPC", "1");
    const auto res_gpc = router.dispatch(gpc, config, false, std::nullopt);
    BOOST_TEST(res_gpc.result_int() == 204);  // same as accepted

    auto dnt = post("/api/v1/tracking/fingerprint", k_valid_body);
    dnt.set("DNT", "1");
    const auto res_dnt = router.dispatch(dnt, config, false, std::nullopt);
    BOOST_TEST(res_dnt.result_int() == 204);

    // Neither was enqueued (dropped before enqueue), but both got the 204.
    BOOST_TEST(queue.get_stats().depth == 0u);
    BOOST_TEST(service.metrics().consent_dropped.load() == 2u);
    BOOST_TEST(service.metrics().accepted.load() == 0u);
}

BOOST_AUTO_TEST_CASE(accepted_and_gpc_responses_are_byte_identical)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto accepted = post("/api/v1/tracking/fingerprint", k_valid_body);
    const auto r1 = router.dispatch(accepted, config, false, std::nullopt);

    auto gpc = post("/api/v1/tracking/fingerprint", k_valid_body);
    gpc.set("Sec-GPC", "1");
    const auto r2 = router.dispatch(gpc, config, false, std::nullopt);

    BOOST_TEST(r1.result_int() == r2.result_int());
    BOOST_TEST(r1.body() == r2.body());  // both empty, no oracle
}

// collected_at is a JSON NUMBER of epoch seconds (the canonical wire form
// shared with FingerprintNormalizer and the fixtures). A numeric value is
// range-checked: stale (> 31 days old) and future (> 1 day ahead) are rejected
// with 400 without enqueuing; a fresh numeric value is accepted (Defect B).
BOOST_AUTO_TEST_CASE(numeric_stale_collected_at_is_rejected)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const long long now = static_cast<long long>(std::time(nullptr));
    const long long stale = now - 40LL * 24LL * 60LL * 60LL;  // 40 days old
    const std::string body = std::string(R"({"slug":"abc123",)")
        + R"("provider":"thumbmark","collected_at":)" + std::to_string(stale)
        + "}";
    auto req = post("/api/v1/tracking/fingerprint", body);
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 400);
    BOOST_TEST(queue.get_stats().depth == 0u);
}

BOOST_AUTO_TEST_CASE(numeric_future_collected_at_is_rejected)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const long long now = static_cast<long long>(std::time(nullptr));
    const long long future = now + 2LL * 24LL * 60LL * 60LL;  // 2 days ahead
    const std::string body = std::string(R"({"slug":"abc123",)")
        + R"("provider":"thumbmark","collected_at":)" + std::to_string(future)
        + "}";
    auto req = post("/api/v1/tracking/fingerprint", body);
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 400);
    BOOST_TEST(queue.get_stats().depth == 0u);
}

BOOST_AUTO_TEST_CASE(valid_numeric_collected_at_is_accepted)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const long long now = static_cast<long long>(std::time(nullptr));
    const std::string body = std::string(R"({"slug":"abc123",)")
        + R"("provider":"thumbmark","visitor_id":"fp-v","fingerprint":"fp-f",)"
        + R"("collected_at":)" + std::to_string(now) + "}";
    auto req = post("/api/v1/tracking/fingerprint", body);
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(queue.get_stats().depth == 1u);
}

// A collected_at sent as a JSON STRING is not the contract; the handler rejects
// it (400) rather than silently skipping the freshness check (documented
// behaviour; Defect B).
BOOST_AUTO_TEST_CASE(string_collected_at_is_rejected)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const char* body =
        R"({"slug":"abc123","provider":"thumbmark","collected_at":"1700000000"})";
    auto req = post("/api/v1/tracking/fingerprint", body);
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 400);
    BOOST_TEST(queue.get_stats().depth == 0u);
}

// A collected_at carrying a fraction (or exponent) is not a JSON integer and
// must be refused (400), not silently truncated to its integer part — otherwise
// `1735000000.9` would bypass the freshness bound as `1735000000` (code-review
// nit: extractJsonIntegerField must end at a JSON value terminator).
BOOST_AUTO_TEST_CASE(fractional_collected_at_is_rejected)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router =
        http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const char* body =
        R"({"slug":"abc123","provider":"thumbmark","collected_at":1735000000.9})";
    auto req = post("/api/v1/tracking/fingerprint", body);
    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 400);
    BOOST_TEST(queue.get_stats().depth == 0u);
}

BOOST_AUTO_TEST_CASE(disabled_tracking_answers_like_unmatched_route)
{
    // Null service: the tracking routes are NOT registered, so a tracking POST
    // answers exactly like any unknown path (404) - never a tracking-specific
    // error or 503 (req 1 / T-217).
    http::Router router = http::RouterBuilder::buildApplicationRouter(nullptr);
    ServerConfig config;

    auto tracking_req = post("/api/v1/tracking/fingerprint", k_valid_body);
    const auto tracking_res =
        router.dispatch(tracking_req, config, false, std::nullopt);

    auto unknown_req = post("/api/v1/definitely/unknown", k_valid_body);
    const auto unknown_res =
        router.dispatch(unknown_req, config, false, std::nullopt);

    BOOST_TEST(tracking_res.result_int() == 404);
    BOOST_TEST(tracking_res.result_int() == unknown_res.result_int());
}

BOOST_AUTO_TEST_SUITE_END()
