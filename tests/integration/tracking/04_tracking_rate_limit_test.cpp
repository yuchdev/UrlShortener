// tracking__04 - per-peer tracking ingest throttle (Task 06.0 subtask 05 req 6
// / req 11; threat model D4 / T-210). The spec stem for this file is
// `02_tracking_rate_limit_test`; stem 02 is already taken by
// `02_tracking_body_limit_streaming_test`, so this takes the next free tracking
// stem (04; 03 is the redirect-isolation test).
//
// Type: integration (the public application router + the ingest front end, with
// a test-controlled IRateLimiter installed on the process command runtime so
// the handler's `apply_tracking_throttle` consults a limiter the test owns).
// Scenario: the throttle key is `tracking:<TCP peer>` and is derived from the
// resolved peer ONLY - an X-Forwarded-For / Forwarded header never changes it;
// over-limit returns a generic 429 with no enqueue; a peerless request shares a
// fixed fallback bucket rather than bypassing the throttle. On failure first
// check: apply_tracking_throttle in src/http/command_bridge.cpp and the
// throttle step ordering in src/tracking/tracking_handlers.cpp.

#define BOOST_TEST_MODULE tracking_rate_limit
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <boost/asio/ip/address.hpp>
#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <url_shortener/app/link_backend.hpp>
#include <url_shortener/composition/command_runtime.hpp>
#include <url_shortener/composition/link_backend_bootstrap.hpp>
#include <url_shortener/core/config.hpp>
#include <url_shortener/http/router.hpp>
#include <url_shortener/http/router_builder.hpp>
#include <url_shortener/storage/i_rate_limiter.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>

namespace bhttp = boost::beast::http;
namespace composition = url_shortener::composition;
using namespace url_shortener;

namespace
{

const char* k_valid_body =
    R"({"slug":"abc123","provider":"thumbmark","visitor_id":"fp-v","fingerprint":"fp-f"})";

bhttp::request<bhttp::string_body> post(const std::string& target,
                                        const std::string& body)
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::post, target, 11};
    r.set(bhttp::field::host, "127.0.0.1");
    r.set(bhttp::field::content_type, "application/json");
    r.body() = body;
    r.prepare_payload();
    return r;
}

/// @brief Installs a process-wide command runtime whose create limiter is a
/// limiter the test controls, so the tracking handler's throttle consults it.
/// Resets both the runtime and the link backend on teardown.
struct ScopedRuntime
{
    explicit ScopedRuntime(std::shared_ptr<::IRateLimiter> limiter)
    {
        app::LinkBackend::reset();
        composition::reset_process_command_runtime();
        ::ServerConfig config;
        auto runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config,
                                               app::LinkBackendHandle {}));
        runtime->create_rate_limiter = std::move(limiter);
        composition::install_process_command_runtime(std::move(runtime));
    }

    ~ScopedRuntime()
    {
        composition::reset_process_command_runtime();
        app::LinkBackend::reset();
    }

    ScopedRuntime(const ScopedRuntime&) = delete;
    ScopedRuntime& operator=(const ScopedRuntime&) = delete;
};

/// @brief A limiter that records the last key and always permits, to prove the
/// key is derived from the TCP peer and never a request header.
class CapturingRateLimiter final : public IRateLimiter
{
public:
    std::string last_key;
    int calls = 0;

    RateLimitDecision Allow(const std::string& key,
                            std::uint64_t,
                            std::chrono::seconds,
                            RateLimitError* error) override
    {
        last_key = key;
        ++calls;
        if (error != nullptr) {
            *error = RateLimitError::none;
        }
        return RateLimitDecision {true, 0, {}};
    }
};

/// @brief A limiter that permits the first @p allow calls then denies (no
/// error), to drive the over-limit 429 deterministically.
class AllowThenDenyRateLimiter final : public IRateLimiter
{
public:
    explicit AllowThenDenyRateLimiter(int allow)
        : m_allow_(allow)
    {
    }

    RateLimitDecision Allow(const std::string&,
                            std::uint64_t,
                            std::chrono::seconds,
                            RateLimitError* error) override
    {
        if (error != nullptr) {
            *error = RateLimitError::none;
        }
        const bool allowed = m_calls_ < m_allow_;
        ++m_calls_;
        return RateLimitDecision {allowed, 0, {}};
    }

private:
    int m_allow_;
    int m_calls_ = 0;
};

boost::asio::ip::address peer(const char* literal)
{
    return boost::asio::ip::make_address(literal);
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_rate_limit)

// The throttle key is `tracking:<TCP peer>`, derived from the resolved peer
// only; an X-Forwarded-For header pointing elsewhere never changes it (D4 /
// T-210).
BOOST_AUTO_TEST_CASE(throttle_key_is_tcp_peer_never_a_header)
{
    auto limiter = std::make_shared<CapturingRateLimiter>();
    ScopedRuntime guard {limiter};

    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;  // default tracking_rate_limit = 60 (throttle active)

    auto req = post("/api/v1/tracking/fingerprint", k_valid_body);
    req.set("X-Forwarded-For", "203.0.113.9");
    req.set("Forwarded", "for=198.51.100.7");
    const auto res = router.dispatch(req, config, false, peer("10.0.0.5"));

    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(limiter->calls == 1);
    // The key is the peer, never the forwarded header value.
    BOOST_TEST(limiter->last_key == "tracking:10.0.0.5");
    BOOST_TEST(limiter->last_key.find("203.0.113.9") == std::string::npos);
    BOOST_TEST(limiter->last_key.find("198.51.100.7") == std::string::npos);
    BOOST_TEST(queue.get_stats().depth == 1u);
}

// A peerless request (no resolved TCP peer) shares a fixed fallback bucket
// rather than bypassing the throttle (fail-closed; D4 / T-210).
BOOST_AUTO_TEST_CASE(throttle_peerless_shares_fixed_bucket)
{
    auto limiter = std::make_shared<CapturingRateLimiter>();
    ScopedRuntime guard {limiter};

    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto req = post("/api/v1/tracking/fingerprint", k_valid_body);
    const auto res = router.dispatch(req, config, false, std::nullopt);

    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(limiter->last_key == "tracking:peer:unknown");
}

// Over-limit returns a generic 429 and does not enqueue; the 429 reflects no
// request input.
BOOST_AUTO_TEST_CASE(over_limit_returns_429_without_enqueue)
{
    auto limiter = std::make_shared<AllowThenDenyRateLimiter>(/*allow=*/2);
    ScopedRuntime guard {limiter};

    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    const auto a =
        router.dispatch(post("/api/v1/tracking/fingerprint", k_valid_body),
                        config,
                        false,
                        peer("203.0.113.5"));
    const auto b =
        router.dispatch(post("/api/v1/tracking/fingerprint", k_valid_body),
                        config,
                        false,
                        peer("203.0.113.5"));
    const auto c =
        router.dispatch(post("/api/v1/tracking/fingerprint", k_valid_body),
                        config,
                        false,
                        peer("203.0.113.5"));

    BOOST_TEST(a.result_int() == 204);
    BOOST_TEST(b.result_int() == 204);
    BOOST_TEST(c.result_int() == 429);
    // Only the two allowed POSTs were enqueued; the throttled one was not.
    BOOST_TEST(queue.get_stats().depth == 2u);
    BOOST_TEST(service.metrics().accepted.load() == 2u);
    BOOST_TEST(service.metrics().throttled.load() == 1u);
    // The 429 body reflects no peer / request input.
    BOOST_TEST(c.body().find("203.0.113.5") == std::string::npos);
}

// Code-review fix: the GPC/DNT consent backstop runs BEFORE the per-peer
// throttle, so an over-budget peer that opts out still gets the uniform 204
// (not 429), is never enqueued, and consumes no throttle budget. Without the
// opt-out the same over-budget peer is throttled (429).
BOOST_AUTO_TEST_CASE(opt_out_answers_204_before_throttle)
{
    // A limiter that always denies: anything that reaches the throttle is 429.
    auto limiter = std::make_shared<AllowThenDenyRateLimiter>(/*allow=*/0);
    ScopedRuntime guard {limiter};

    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    // Baseline: over-budget peer WITHOUT an opt-out is throttled.
    const auto denied =
        router.dispatch(post("/api/v1/tracking/fingerprint", k_valid_body),
                        config,
                        false,
                        peer("203.0.113.5"));
    BOOST_TEST(denied.result_int() == 429);

    // Same over-budget peer WITH Sec-GPC: 1 -> uniform 204 (consent before
    // throttle), never 429.
    auto gpc = post("/api/v1/tracking/fingerprint", k_valid_body);
    gpc.set("Sec-GPC", "1");
    const auto gpc_res =
        router.dispatch(gpc, config, false, peer("203.0.113.5"));
    BOOST_TEST(gpc_res.result_int() == 204);

    // DNT: 1 behaves identically.
    auto dnt = post("/api/v1/tracking/fingerprint", k_valid_body);
    dnt.set("DNT", "1");
    const auto dnt_res =
        router.dispatch(dnt, config, false, peer("203.0.113.5"));
    BOOST_TEST(dnt_res.result_int() == 204);

    // The two opted-out requests were dropped before enqueue and before the
    // throttle: nothing enqueued, only the baseline consumed throttle budget.
    BOOST_TEST(queue.get_stats().depth == 0u);
    BOOST_TEST(service.metrics().consent_dropped.load() == 2u);
    BOOST_TEST(service.metrics().throttled.load() == 1u);
    // The 204 bodies reflect no peer/request input.
    BOOST_TEST(gpc_res.body().empty());
}

// The beacon endpoint is throttled on the same per-peer key.
BOOST_AUTO_TEST_CASE(beacon_endpoint_is_throttled_on_the_peer)
{
    auto limiter = std::make_shared<CapturingRateLimiter>();
    ScopedRuntime guard {limiter};

    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    auto req = post("/api/v1/tracking/redirect-beacon", k_valid_body);
    req.set("X-Forwarded-For", "203.0.113.9");
    const auto res = router.dispatch(req, config, false, peer("10.0.0.6"));

    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(limiter->last_key == "tracking:10.0.0.6");
}

BOOST_AUTO_TEST_SUITE_END()
