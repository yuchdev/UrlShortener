// admin__28 - admin_auth.db stays 0600 in a 0700 dir after tracking writes
// (Task 06.0 subtask 06; REQUIRED, POSIX).
//
// Type: integration (real SQLite admin store). Scenario: after
// SqlIdentitySchema::Bootstrap AND after the tracking worker writes identity /
// tracking_event rows over its own writer-dedicated connections, the
// <admin-data-dir>/admin_auth.db file is still mode 0600 inside a 0700 data
// directory - the worker's own connection and schema bootstrap never relax the
// file-mode invariant. On failure first check: AdminAuthStore file creation
// mode and the SQL identity repositories' connection handling.

#define BOOST_TEST_MODULE identity_db_file_mode
#include <chrono>
#include <string>

#include <boost/test/unit_test.hpp>

#if !defined(_WIN32)
#    include <sys/stat.h>
#endif

#include <filesystem>

#include "../../unit/admin/support/tracking_worker_harness.hpp"
#include "url_shortener/admin/service/admin_auth_store.hpp"
#include "url_shortener/analytics/identity_hasher.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/risk_score.hpp"
#include "url_shortener/fingerprint/suspicion_analyzer.hpp"
#include "url_shortener/storage/sql/sql_fingerprint_repository.hpp"
#include "url_shortener/storage/sql/sql_identity_schema.hpp"
#include "url_shortener/storage/sql/sql_ip_address_repository.hpp"
#include "url_shortener/storage/sql/sql_tracking_event_repository.hpp"
#include "url_shortener/storage/sql/sql_visitor_profile_repository.hpp"
#include "url_shortener/tracking/bounded_tracking_queue.hpp"
#include "url_shortener/tracking/tracking_ingest_worker.hpp"

using namespace url_shortener;
namespace fs = std::filesystem;

namespace
{

#if !defined(_WIN32)
int file_mode(const std::string& path)
{
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) {
        return -1;
    }
    return st.st_mode & 0777;
}
#endif

}  // namespace

BOOST_AUTO_TEST_SUITE(identity_db_file_mode)

#if !defined(_WIN32)
BOOST_AUTO_TEST_CASE(db_stays_0600_in_0700_dir_after_tracking_writes)
{
    // A fresh 0700 data directory under the system temp dir (never the repo).
    const fs::path dir = fs::temp_directory_path()
        / fs::path("urlshortener_admin28_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    fs::permissions(dir,
                    fs::perms::owner_all,
                    fs::perm_options::replace);  // 0700

    std::string db_path;
    {
        admin::AdminAuthStore store(dir.string());
        db_path = store.path();
        storage::sql::SqlIdentitySchema::Bootstrap(store.session(),
                                                   /*is_postgres=*/false);

        BOOST_TEST(file_mode(db_path) == 0600);

        // Writer-dedicated repos over the same file (own connections, short
        // busy_timeout), exactly as main.cpp wires the worker.
        storage::sql::SqlVisitorProfileRepository visitors(db_path, 250);
        storage::sql::SqlFingerprintRepository fingerprints(db_path, 250);
        storage::sql::SqlIpAddressRepository ips(db_path, 250);
        storage::sql::SqlTrackingEventRepository events(db_path, 250);
        analytics::IdentityHasher hasher("admin28-identity-salt");
        fingerprint::FingerprintNormalizer normalizer;
        fingerprint::SuspicionAnalyzer analyzer {
            fingerprint::RiskThresholds {}};
        tracking_test::FakeLinkStore links;
        links.addLive("live", "link-1");
        ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
        tracking::BoundedTrackingQueue queue {64};
        for (int i = 0; i < 5; ++i) {
            queue.try_enqueue(tracking_test::makeItem(
                "live",
                "thumbmark",
                tracking_test::makePayload("fp-vis-" + std::to_string(i),
                                           "fp-print-" + std::to_string(i)),
                "203.0.113.5"));
        }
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

        bool any = false;
        std::string err;
        BOOST_TEST(events.HasAny(&any, &err));
        BOOST_TEST(any);  // the worker actually wrote over SQLite
    }

    // After bootstrap AND tracking writes: file still 0600, dir still 0700.
    BOOST_TEST(file_mode(db_path) == 0600);
    BOOST_TEST(file_mode(dir.string()) == 0700);

    fs::remove_all(dir);
}
#endif

BOOST_AUTO_TEST_SUITE_END()
