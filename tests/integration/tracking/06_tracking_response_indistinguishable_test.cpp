// tracking__06 - no-oracle: the public tracking response is indistinguishable
// across link state and across accept vs. drop-on-overflow (Task 06.0 subtask
// 05 req 13; threat model "No link-state oracle"). The spec stem for this file
// is `05_tracking_response_indistinguishable_test`; stems 02-05 are taken, so
// this takes the next free tracking stem (06).
//
// tracking__01 already proves accepted-vs-GPC byte identity and
// disabled-equals- unmatched. This test pins the remaining no-oracle legs: (1)
// a grammar-valid POST whose slug would resolve to an existing, a missing, or a
// disabled link returns a byte-identical response (the handler never resolves
// the slug - that happens only on the worker after the response was sent); (2)
// an accepted POST and a dropped-on-overflow POST return a byte-identical
// response; (3) disabled tracking answers exactly like an unmatched route. Only
// slug GRAMMAR (400) vs. grammar-valid (204) differs, which reveals nothing
// about any link.
//
// Type: integration (public application router + ingest front end; no worker,
// no DB - the point is that the response carries no link-state information). On
// failure first check: handle() in src/tracking/tracking_handlers.cpp (it must
// return the same accepted_response in every accept/drop/consent path).

#define BOOST_TEST_MODULE tracking_response_indistinguishable
#include <regex>
#include <sstream>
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
                                        const std::string& slug)
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::post, target, 11};
    r.set(bhttp::field::host, "127.0.0.1");
    r.set(bhttp::field::content_type, "application/json");
    r.body() = std::string(R"({"slug":")") + slug
        + R"(","provider":"thumbmark","visitor_id":"fp-v","fingerprint":"fp-f"})";
    r.prepare_payload();
    return r;
}

/// @brief Masks the per-request random 32-hex request id (carried in the
/// `X-Request-Id` header and, for error bodies, the `request_id` field) with a
/// fixed placeholder. The request id is unique per request by design and is NOT
/// derived from link state, so it is never a link-state oracle; masking it lets
/// the comparison assert everything else is byte-identical.
std::string mask_request_id(std::string text)
{
    static const std::regex hex32(R"([0-9a-f]{32})");
    return std::regex_replace(text, hex32, "RID");
}

/// @brief A full serialized, request-id-masked "signature" (status line +
/// headers + body) of a response, so the comparison is byte-for-byte modulo the
/// inherently-unique request id.
std::string signature(const bhttp::response<bhttp::string_body>& res)
{
    std::ostringstream os;
    os << res;
    return mask_request_id(os.str());
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_response_indistinguishable)

// Three grammar-valid slugs that would resolve on the worker to an existing, a
// missing, and a disabled link respectively all produce a byte-identical
// response: the handler never resolves link state (no oracle).
BOOST_AUTO_TEST_CASE(link_state_does_not_leak_into_the_response)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const auto existing =
        router.dispatch(post("/api/v1/tracking/fingerprint", "exists1"),
                        config,
                        false,
                        std::nullopt);
    const auto missing =
        router.dispatch(post("/api/v1/tracking/fingerprint", "gone123"),
                        config,
                        false,
                        std::nullopt);
    const auto disabled =
        router.dispatch(post("/api/v1/tracking/fingerprint", "disbld"),
                        config,
                        false,
                        std::nullopt);

    BOOST_TEST(existing.result_int() == 204);
    BOOST_TEST(signature(existing) == signature(missing));
    BOOST_TEST(signature(existing) == signature(disabled));
    // All three were enqueued (link state is resolved later, on the worker).
    BOOST_TEST(queue.get_stats().depth == 3u);
}

// An accepted POST and a dropped-on-overflow POST return a byte-identical
// response: the queue depth is never an oracle.
BOOST_AUTO_TEST_CASE(accept_and_overflow_drop_are_byte_identical)
{
    tracking::BoundedTrackingQueue queue {1};  // capacity 1: the 2nd overflows
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const auto accepted =
        router.dispatch(post("/api/v1/tracking/fingerprint", "slugaa"),
                        config,
                        false,
                        std::nullopt);
    const auto dropped =
        router.dispatch(post("/api/v1/tracking/fingerprint", "slugbb"),
                        config,
                        false,
                        std::nullopt);

    BOOST_TEST(accepted.result_int() == 204);
    BOOST_TEST(signature(accepted) == signature(dropped));
    BOOST_TEST(service.metrics().accepted.load() == 1u);
    BOOST_TEST(service.metrics().dropped_overflow.load() == 1u);
}

// Disabled tracking (null service: routes not registered) answers exactly like
// an unmatched route - same status and body (T-217).
BOOST_AUTO_TEST_CASE(disabled_tracking_matches_unmatched_route)
{
    http::Router router = http::RouterBuilder::buildApplicationRouter(nullptr);
    ServerConfig config;

    const auto tracking =
        router.dispatch(post("/api/v1/tracking/fingerprint", "slugaa"),
                        config,
                        false,
                        std::nullopt);
    const auto unknown =
        router.dispatch(post("/api/v1/definitely/unknown", "slugaa"),
                        config,
                        false,
                        std::nullopt);

    BOOST_TEST(tracking.result_int() == 404);
    BOOST_TEST(tracking.result_int() == unknown.result_int());
    BOOST_TEST(mask_request_id(tracking.body())
               == mask_request_id(unknown.body()));
}

// A grammar-INVALID slug returns 400 (the only permitted difference); this is
// the control proving the no-oracle checks above are not vacuous.
BOOST_AUTO_TEST_CASE(invalid_slug_grammar_is_the_only_difference)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const auto good =
        router.dispatch(post("/api/v1/tracking/fingerprint", "goodsl"),
                        config,
                        false,
                        std::nullopt);
    const auto bad =
        router.dispatch(post("/api/v1/tracking/fingerprint", "bad/slug!!"),
                        config,
                        false,
                        std::nullopt);

    BOOST_TEST(good.result_int() == 204);
    BOOST_TEST(bad.result_int() == 400);
}

BOOST_AUTO_TEST_SUITE_END()
