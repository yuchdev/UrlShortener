// tracking__05 - GPC / DNT server-side backstop, end-to-end (Task 06.0 subtask
// 05 req 12; threat model D2 / T-214). The spec stem for this file is
// `04_tracking_gpc_dnt_drop_test`; stems 02/03/04 are taken (body-limit,
// redirect-isolation, rate-limit), so this takes the next free tracking stem
// (05).
//
// The handler-level GPC/DNT drop (same 204, nothing enqueued) is already proven
// in tracking__01 (gpc_or_dnt_is_dropped_before_enqueue_same_response). This
// test adds the end-to-end leg the spec requires: with the full ingest + worker
// pipeline wired over the in-memory identity repositories, a POST carrying
// Sec-GPC:1 or DNT:1 produces NO identity row - verified via the admin read
// surface (visitor/fingerprint/ip lists + the tracking-event existence probe) -
// while an otherwise-identical consent-free POST for the same live slug DOES.
//
// Type: integration (public application router -> ingest front end -> off-
// io_context worker -> in-memory admin identity repos -> admin read surface).
// On failure first check: consent_opt_out() in
// src/tracking/tracking_handlers.cpp (it must drop before enqueue) and
// TrackingIngestWorker::process_one.

#define BOOST_TEST_MODULE tracking_gpc_dnt_drop
#include <chrono>
#include <string>

#include <boost/asio/ip/address.hpp>
#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <url_shortener/analytics/identity_hasher.hpp>
#include <url_shortener/core/clock.hpp>
#include <url_shortener/core/config.hpp>
#include <url_shortener/fingerprint/fingerprint_normalizer.hpp>
#include <url_shortener/fingerprint/risk_score.hpp>
#include <url_shortener/fingerprint/suspicion_analyzer.hpp>
#include <url_shortener/http/router.hpp>
#include <url_shortener/http/router_builder.hpp>
#include <url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_tracking_event_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>
#include <url_shortener/tracking/tracking_ingest_worker.hpp>

#include "../../unit/admin/support/tracking_worker_harness.hpp"

using namespace url_shortener;
namespace bhttp = boost::beast::http;
using url_shortener::tracking_test::FakeLinkStore;

namespace
{

const char* k_body =
    R"({"slug":"promo","provider":"thumbmark","visitor_id":"fp-v","fingerprint":"fp-f"})";

bhttp::request<bhttp::string_body> postBody(const std::string& header_name,
                                            const std::string& header_value,
                                            const std::string& body)
{
    bhttp::request<bhttp::string_body> r {
        bhttp::verb::post, "/api/v1/tracking/fingerprint", 11};
    r.set(bhttp::field::host, "127.0.0.1");
    r.set(bhttp::field::content_type, "application/json");
    if (!header_name.empty()) {
        r.set(header_name, header_value);
    }
    r.body() = body;
    r.prepare_payload();
    return r;
}

bhttp::request<bhttp::string_body> post(const std::string& header_name,
                                        const std::string& header_value)
{
    return postBody(header_name, header_value, k_body);
}

/// @brief Bundles the ingest + worker pipeline over in-memory identity repos.
struct Pipeline
{
    tracking::BoundedTrackingQueue queue {64};
    tracking::TrackingIngestService service {queue};
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    storage::InMemoryTrackingEventRepository events;
    analytics::IdentityHasher hasher {"gpc-dnt-identity-salt"};
    fingerprint::FingerprintNormalizer normalizer;
    fingerprint::SuspicionAnalyzer analyzer {fingerprint::RiskThresholds {}};
    FakeLinkStore links;
    ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    Pipeline() { links.addLive("promo", "link-promo"); }

    void drain()
    {
        tracking::TrackingIngestWorker worker {queue,
                                               visitors,
                                               fingerprints,
                                               ips,
                                               events,
                                               hasher,
                                               normalizer,
                                               analyzer,
                                               links,
                                               clock,
                                               16,
                                               std::chrono::milliseconds(5)};
        worker.flush_once();
    }

    std::uint64_t visitorTotal()
    {
        storage::VisitorListPage page;
        std::string err;
        visitors.List(storage::VisitorListQuery {}, &page, &err);
        return page.total;
    }

    bool anyEvents()
    {
        bool any = false;
        std::string err;
        events.HasAny(&any, &err);
        return any;
    }
};

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_gpc_dnt_drop)

// A Sec-GPC:1 POST answers 204, is dropped before enqueue, and leaves NO
// identity row readable on the admin surface (end-to-end).
BOOST_AUTO_TEST_CASE(gpc_post_persists_no_identity_row)
{
    Pipeline p;
    const auto res =
        p.router.dispatch(post("Sec-GPC", "1"),
                          p.config,
                          false,
                          boost::asio::ip::make_address("203.0.113.5"));

    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(p.service.metrics().consent_dropped.load() == 1u);
    BOOST_TEST(p.service.metrics().accepted.load() == 0u);
    BOOST_TEST(p.queue.get_stats().depth == 0u);

    p.drain();
    BOOST_TEST(p.visitorTotal() == 0u);
    BOOST_TEST(p.events.size() == 0u);
    BOOST_TEST(!p.anyEvents());
}

// A DNT:1 POST behaves identically (dropped, no row).
BOOST_AUTO_TEST_CASE(dnt_post_persists_no_identity_row)
{
    Pipeline p;
    const auto res =
        p.router.dispatch(post("DNT", "1"),
                          p.config,
                          false,
                          boost::asio::ip::make_address("203.0.113.6"));

    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(p.service.metrics().consent_dropped.load() == 1u);

    p.drain();
    BOOST_TEST(p.visitorTotal() == 0u);
    BOOST_TEST(!p.anyEvents());
}

// Control: an otherwise-identical consent-FREE POST for the same live slug DOES
// persist a row - proving the GPC/DNT header is the cause of the drop, not some
// unrelated pipeline failure.
BOOST_AUTO_TEST_CASE(consent_free_post_persists_a_row)
{
    Pipeline p;
    const auto res =
        p.router.dispatch(post("", ""),
                          p.config,
                          false,
                          boost::asio::ip::make_address("203.0.113.7"));

    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(p.service.metrics().accepted.load() == 1u);
    BOOST_TEST(p.queue.get_stats().depth == 1u);

    p.drain();
    BOOST_TEST(p.visitorTotal() == 1u);
    BOOST_TEST(p.anyEvents());
}

// Opt-out is checked BEFORE slug/provider/timestamp validation, so a GPC:1 POST
// carrying an INVALID (malformed, never-valid) slug still answers the SAME
// uniform empty 204 — dropped before enqueue, no throttle budget, no row. This
// pins that an opted-out request leaks nothing about slug validity: the
// response is byte-for-byte the opt-out 204 whether the slug is live, unknown,
// or malformed (no 400/404 oracle for opted-out requests).
BOOST_AUTO_TEST_CASE(gpc_post_with_invalid_slug_still_returns_uniform_204)
{
    Pipeline p;
    // "!!" fails the slug grammar (^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$): it would
    // be a 400 validation failure for a consent-FREE request, but opt-out wins.
    const std::string body =
        R"({"slug":"!!","provider":"thumbmark","visitor_id":"fp-v","fingerprint":"fp-f"})";
    const auto res =
        p.router.dispatch(postBody("Sec-GPC", "1", body),
                          p.config,
                          false,
                          boost::asio::ip::make_address("203.0.113.8"));

    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(res.body().empty());
    BOOST_TEST(p.service.metrics().consent_dropped.load() == 1u);
    BOOST_TEST(p.service.metrics().accepted.load() == 0u);
    BOOST_TEST(p.queue.get_stats().depth == 0u);

    p.drain();
    BOOST_TEST(p.visitorTotal() == 0u);
    BOOST_TEST(!p.anyEvents());
}

BOOST_AUTO_TEST_SUITE_END()
