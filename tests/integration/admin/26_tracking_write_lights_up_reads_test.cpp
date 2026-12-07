// admin__26 - a public tracking POST lights up the admin identity reads (Task
// 06.0 subtask 06; integration).
//
// Type: integration (the public tracking handler + ingest front end over a
// BoundedTrackingQueue, the off-io_context worker over writer-dedicated SQL
// identity repos on the real SQLite admin store, then the admin read-side repos
// read it back). Scenario: a well-formed POST to /api/v1/tracking/fingerprint on
// the public router enqueues a self-contained item; the worker drains it and
// persists identity + tracking_event rows into admin_auth.db; the admin reads
// (visitor list + the tracking.available existence probe) then read NON-ZERO over
// the same real SQLite store - end to end, with the request path itself opening
// no database. On failure first check: tracking_handlers.cpp (enqueue),
// TrackingIngestWorker::process_one (persist), and the SQL identity repositories.

#define BOOST_TEST_MODULE tracking_write_lights_up_reads
#include <chrono>
#include <string>

#include <boost/asio/ip/address.hpp>
#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include <filesystem>

#if !defined(_WIN32)
#    include <unistd.h>
#endif

#include "url_shortener/admin/service/admin_auth_store.hpp"
#include "url_shortener/analytics/identity_hasher.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/risk_score.hpp"
#include "url_shortener/fingerprint/suspicion_analyzer.hpp"
#include "url_shortener/http/router.hpp"
#include "url_shortener/http/router_builder.hpp"
#include "url_shortener/storage/sql/sql_fingerprint_repository.hpp"
#include "url_shortener/storage/sql/sql_identity_schema.hpp"
#include "url_shortener/storage/sql/sql_ip_address_repository.hpp"
#include "url_shortener/storage/sql/sql_tracking_event_repository.hpp"
#include "url_shortener/storage/sql/sql_visitor_profile_repository.hpp"
#include "url_shortener/tracking/bounded_tracking_queue.hpp"
#include "url_shortener/tracking/tracking_ingest_service.hpp"
#include "url_shortener/tracking/tracking_ingest_worker.hpp"

#include "../../unit/admin/support/tracking_worker_harness.hpp"

using namespace url_shortener;
namespace bhttp = boost::beast::http;
namespace fs = std::filesystem;

namespace
{

bhttp::request<bhttp::string_body> post(const std::string& target,
                                        const std::string& body)
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::post, target, 11};
    r.set(bhttp::field::host, "127.0.0.1");
    r.set(bhttp::field::content_type, "application/json");
    r.set(bhttp::field::referer, "https://ref.example.com/landing?x=1");
    r.body() = body;
    r.prepare_payload();
    return r;
}

}  // namespace

BOOST_AUTO_TEST_SUITE(tracking_write_lights_up_reads)

BOOST_AUTO_TEST_CASE(public_post_populates_admin_identity_reads)
{
    const fs::path dir = fs::temp_directory_path()
        / fs::path("urlshortener_admin26_"
#if !defined(_WIN32)
                   + std::to_string(::getpid())
#endif
          );
    fs::remove_all(dir);
    fs::create_directories(dir);

    admin::AdminAuthStore store(dir.string());
    const std::string db_path = store.path();
    storage::sql::SqlIdentitySchema::Bootstrap(store.session(),
                                               /*is_postgres=*/false);

    // Public ingest front end + router (what the public listener wires).
    tracking::BoundedTrackingQueue queue {64};
    tracking::TrackingIngestService service {queue};
    http::Router router = http::RouterBuilder::buildApplicationRouter(&service);
    ServerConfig config;

    // Off-io_context worker over writer-dedicated SQL identity repos (own
    // connections + short busy_timeout), exactly as main.cpp wires it.
    storage::sql::SqlVisitorProfileRepository w_visitors {db_path, 250};
    storage::sql::SqlFingerprintRepository w_fingerprints {db_path, 250};
    storage::sql::SqlIpAddressRepository w_ips {db_path, 250};
    storage::sql::SqlTrackingEventRepository w_events {db_path, 250};
    analytics::IdentityHasher id_hasher {"admin26-identity-salt"};
    fingerprint::FingerprintNormalizer normalizer;
    fingerprint::SuspicionAnalyzer analyzer {fingerprint::RiskThresholds {}};
    tracking_test::FakeLinkStore links;
    links.addLive("promo", "link-promo");
    ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
    tracking::TrackingIngestWorker worker {queue,
                                           w_visitors,
                                           w_fingerprints,
                                           w_ips,
                                           w_events,
                                           id_hasher,
                                           normalizer,
                                           analyzer,
                                           links,
                                           clock,
                                           16,
                                           std::chrono::milliseconds(5)};

    // A public POST on the public router: validated + enqueued, no DB on this
    // (request) thread. The peer is a resolved TCP address (never a header).
    const std::string body =
        R"({"slug":"promo","provider":"thumbmark","visitor_id":"vis-26",)"
        R"("fingerprint":"fp-26","browser_family":"Chrome"})";
    auto req = post("/api/v1/tracking/fingerprint", body);
    const auto res = router.dispatch(
        req, config, false, boost::asio::ip::make_address("203.0.113.5"));
    BOOST_TEST(res.result_int() == 204);
    BOOST_TEST(service.metrics().accepted.load() == 1u);

    // The worker drains the queue and persists over the real SQLite admin store.
    worker.flush_once();
    BOOST_TEST(worker.metrics().written.load() == 1u);

    // Admin reads (fresh read-side repos over the same file) now read NON-ZERO.
    std::string err;
    storage::sql::SqlVisitorProfileRepository r_visitors {db_path};
    storage::VisitorListPage vpage;
    BOOST_REQUIRE(r_visitors.List(storage::VisitorListQuery {}, &vpage, &err));
    BOOST_TEST(vpage.total >= 1u);
    BOOST_REQUIRE(!vpage.items.empty());
    // The surrogate id is a 32-hex opaque id, never a hash.
    BOOST_TEST(vpage.items[0].id.size() == 32u);

    // The tracking.available existence probe (behind analytics.overview) is true.
    storage::sql::SqlTrackingEventRepository r_events {db_path};
    bool any = false;
    BOOST_REQUIRE(r_events.HasAny(&any, &err));
    BOOST_TEST(any);

    // Per-slug identity counts (behind analytics.links) read non-zero for the slug.
    std::map<std::string, storage::SlugIdentityCounts> counts;
    BOOST_REQUIRE(r_events.PerSlugCounts(storage::AnalyticsRange {}, {"promo"},
                                         &counts, &err));
    BOOST_TEST(counts["promo"].total_events >= 1u);
    BOOST_TEST(counts["promo"].unique_visitors >= 1u);

    fs::remove_all(dir);
}

BOOST_AUTO_TEST_SUITE_END()
