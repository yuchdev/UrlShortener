// admin__45 - no PII in logs / metric labels / error bodies (Task 06.0 subtask
// 06; threat model T-211 / T-213).
//
// Type: unit (worker over the in-memory identity repositories with the process
// logger routed to a private temp file; a failing tracking-event repo drives
// the backend-fail path; the ingest front end drives drop-overflow; the public
// handler drives a validation error body). Scenario: across the accept/written,
// drop-overflow, normalize-fail, and backend-fail paths, no raw IP / UA /
// provider payload / visitor id / fingerprint value / identity salt / provider
// request id appears in any captured log line; ingest/worker metrics are
// count-only atomics with no identifying label; a handler validation failure
// reflects no raw input. Boundaries: the four paths; every PII sentinel swept
// against the log file and the error body. On failure first check: log_drop()
// in src/tracking/tracking_ingest_worker.cpp (it must emit a fixed reason only)
// and reject_response() in src/tracking/tracking_handlers.cpp.

#define BOOST_TEST_MODULE tracking_log_pii_scan
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#if !defined(_WIN32)
#    include <unistd.h>
#endif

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
#include <url_shortener/observability/logger.hpp>
#include <url_shortener/observability/logger_factory.hpp>
#include <url_shortener/observability/logging_config.hpp>
#include <url_shortener/storage/i_tracking_event_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_tracking_event_repository.hpp>
#include <url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>
#include <url_shortener/tracking/tracking_ingest_worker.hpp>

#include "support/tracking_worker_harness.hpp"

using namespace url_shortener;
namespace obs = url_shortener::observability;
namespace bhttp = boost::beast::http;
namespace fs = std::filesystem;
using url_shortener::tracking_test::FakeLinkStore;
using url_shortener::tracking_test::makeItem;
using url_shortener::tracking_test::makePayload;

namespace
{

// PII sentinels that must never reach a log line, a metric label, or an error
// body. Each is a distinctive token so a leak is unambiguous. These are fake
// test values, not real credentials.
const char* k_raw_ip = "198.51.100.23";  // RFC 5737 raw peer IP
const char* k_user_agent = "UA-sentinel-value-9a1";  // transient UA
const char* k_visitor_id = "VIS-sentinel-value-7b2";  // raw client visitor id
const char* k_fingerprint = "FP-sentinel-value-3c4";  // raw client fp value
const char* k_salt_value = "identity-salt-sentinel-d5";  // the HMAC salt
const char* k_pro_request_id = "pro-req-sentinel-f60";  // provider request id

/// @brief A tracking-event repo whose Insert always fails, to drive the
/// backend-fail path deterministically (the identity upserts still succeed on
/// the in-memory repos; only the join-row Insert fails).
class FailingTrackingEventRepository final
    : public storage::ITrackingEventRepository
{
public:
    bool Insert(const storage::TrackingEventRecord&,
                std::string* error) override
    {
        if (error != nullptr) {
            *error = "forced_backend_failure";  // value-free reason
        }
        return false;
    }
    bool HasAny(bool* out, std::string*) override
    {
        if (out != nullptr) {
            *out = false;
        }
        return true;
    }
    bool PerSlugCounts(const storage::AnalyticsRange&,
                       const std::vector<std::string>&,
                       std::map<std::string, storage::SlugIdentityCounts>* out,
                       std::string*) override
    {
        if (out != nullptr) {
            out->clear();
        }
        return true;
    }
    bool HasVisitorFingerprintEvent(const std::string&,
                                    const std::string&,
                                    bool* out,
                                    std::string*) override
    {
        if (out != nullptr) {
            *out = false;
        }
        return true;
    }
    bool HasVisitorIpEvent(const std::string&,
                           const std::string&,
                           bool* out,
                           std::string*) override
    {
        if (out != nullptr) {
            *out = false;
        }
        return true;
    }
};

std::string read_all(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
}

fs::path unique_log_path()
{
    const fs::path dir = fs::temp_directory_path() / "url_shortener_admin45";
    fs::create_directories(dir);
    return dir / ("tracking_pii_" + std::to_string(::getpid()) + ".log");
}

/// @brief An item carrying every PII sentinel in its transient fields +
/// payload.
tracking::TrackingIngestItem sentinelItem(const std::string& slug,
                                          const std::string& payload)
{
    auto item = makeItem(
        slug, "thumbmark", payload, k_raw_ip, "https://ref.example.com/p?q=1");
    item.user_agent = k_user_agent;
    item.provider_request_id = k_pro_request_id;
    return item;
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_log_pii_scan)

// Scenario: the accept/written, normalize-fail, and backend-fail worker paths
//   write nothing identifying to the log; drop-overflow is count-only too.
// Boundaries: every PII sentinel swept against the captured log.
BOOST_AUTO_TEST_CASE(no_pii_in_logs_across_all_paths)
{
    const fs::path log_path = unique_log_path();
    fs::remove(log_path);

    obs::LoggingConfig cfg;
    cfg.sink = obs::LogSink::File;
    cfg.file_path = log_path.string();
    cfg.level = obs::LogLevel::Info;  // captures info + warn (log_drop is warn)
    std::string ierr;
    BOOST_REQUIRE_MESSAGE(obs::LoggerFactory::Initialize(cfg, &ierr), ierr);

    // --- written (accept) + normalize-fail over succeeding repos ----------
    {
        storage::InMemoryVisitorProfileRepository visitors;
        storage::InMemoryFingerprintRepository fingerprints;
        storage::InMemoryIpAddressRepository ips;
        storage::InMemoryTrackingEventRepository events;
        analytics::IdentityHasher hasher {k_salt_value};
        fingerprint::FingerprintNormalizer normalizer;
        fingerprint::SuspicionAnalyzer analyzer {
            fingerprint::RiskThresholds {}};
        FakeLinkStore links;
        links.addLive("live", "link-1");
        ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
        tracking::BoundedTrackingQueue queue {64};

        // written path: a valid item carrying all the sentinels.
        queue.try_enqueue(
            sentinelItem("live", makePayload(k_visitor_id, k_fingerprint)));
        // normalize-fail path: a payload that is not a JSON object.
        auto bad = sentinelItem(
            "live", "this-is-" + std::string(k_visitor_id) + "-not-json");
        queue.try_enqueue(bad);

        tracking::TrackingIngestWorker worker(queue,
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
                                              std::chrono::milliseconds(5));
        worker.flush_once();
        BOOST_TEST(worker.metrics().written.load() == 1u);
        BOOST_TEST(worker.metrics().dropped_normalize_fail.load() == 1u);
    }

    // --- backend-fail over a failing tracking-event repo ------------------
    {
        storage::InMemoryVisitorProfileRepository visitors;
        storage::InMemoryFingerprintRepository fingerprints;
        storage::InMemoryIpAddressRepository ips;
        FailingTrackingEventRepository events;
        analytics::IdentityHasher hasher {k_salt_value};
        fingerprint::FingerprintNormalizer normalizer;
        fingerprint::SuspicionAnalyzer analyzer {
            fingerprint::RiskThresholds {}};
        FakeLinkStore links;
        links.addLive("live", "link-1");
        ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
        tracking::BoundedTrackingQueue queue {64};
        queue.try_enqueue(
            sentinelItem("live", makePayload(k_visitor_id, k_fingerprint)));

        tracking::TrackingIngestWorker worker(queue,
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
                                              std::chrono::milliseconds(5));
        worker.flush_once();
        BOOST_TEST(worker.metrics().dropped_backend_fail.load() == 1u);
    }

    // --- drop-overflow over the ingest front end --------------------------
    {
        tracking::BoundedTrackingQueue queue {1};
        tracking::TrackingIngestService service {queue};
        BOOST_TEST(service.enqueue(
            sentinelItem("live", makePayload(k_visitor_id, k_fingerprint))));
        BOOST_TEST(!service.enqueue(
            sentinelItem("live", makePayload(k_visitor_id, k_fingerprint))));
        BOOST_TEST(service.metrics().accepted.load() == 1u);
        BOOST_TEST(service.metrics().dropped_overflow.load() == 1u);
    }

    // Close + flush the file sink (re-init to stderr), then sweep the log.
    obs::LoggingConfig off;
    off.sink = obs::LogSink::Stderr;
    std::string oerr;
    BOOST_REQUIRE(obs::LoggerFactory::Initialize(off, &oerr));

    const std::string logs = read_all(log_path);
    // The log must be non-empty (the drop paths DID log a values-free reason),
    // so the absence-of-PII assertions below are not vacuous.
    BOOST_TEST(logs.find("tracking item dropped") != std::string::npos);
    for (const char* pii : {k_raw_ip,
                            k_user_agent,
                            k_visitor_id,
                            k_fingerprint,
                            k_salt_value,
                            k_pro_request_id})
    {
        BOOST_TEST(logs.find(pii) == std::string::npos,
                   "PII sentinel leaked into the log: " << pii);
    }

    fs::remove(log_path);
}

// Scenario: a handler validation failure returns a fixed error body that
//   reflects none of the raw request input (T-211).
// On failure first check: reject_response in tracking_handlers.cpp.
BOOST_AUTO_TEST_CASE(validation_error_body_reflects_no_input)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    // A bad slug carrying PII sentinels in the body; the 400 must echo none of
    // it.
    bhttp::request<bhttp::string_body> req {
        bhttp::verb::post, "/api/v1/tracking/fingerprint", 11};
    req.set(bhttp::field::host, "127.0.0.1");
    req.set(bhttp::field::content_type, "application/json");
    req.set(bhttp::field::user_agent, k_user_agent);
    req.body() = std::string("{\"slug\":\"bad/slug!!\",\"visitor_id\":\"")
        + k_visitor_id + "\",\"fingerprint\":\"" + k_fingerprint + "\"}";
    req.prepare_payload();

    const auto res = router.dispatch(req, config, false, std::nullopt);
    BOOST_TEST(res.result_int() == 400);
    const std::string body = res.body();
    BOOST_TEST(body.find(k_visitor_id) == std::string::npos);
    BOOST_TEST(body.find(k_fingerprint) == std::string::npos);
    BOOST_TEST(body.find(k_user_agent) == std::string::npos);
    BOOST_TEST(body.find("bad/slug") == std::string::npos);
    BOOST_TEST(queue.get_stats().depth == 0u);  // not enqueued
}

BOOST_AUTO_TEST_SUITE_END()
