// admin__27 - admin login survives a tracking write flood (Task 06.0 subtask
// 06; REQUIRED; D5 / T-207).
//
// Type: integration (real SQLite admin store; the tracking worker and the auth
// broker contend on the one admin_auth.db single-writer lock through separate
// connections). Scenario: with the BoundedTrackingQueue saturated and the
// worker writing continuously, an admin login (session insert + auth_audit_log
// append) still succeeds within a bounded time and its audit row persists -
// proving the worker drops/yields under contention (short busy_timeout +
// batched drain) and never starves auth writes. On failure first check: the
// worker's busy_timeout / batch / flush bounds and AdminAuthStore's 5s session
// busy_timeout.

#define BOOST_TEST_MODULE tracking_flood_vs_admin_login
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>

#if !defined(_WIN32)
#    include <unistd.h>
#endif

#include "../../unit/admin/support/tracking_worker_harness.hpp"
#include "url_shortener/admin/service/admin_auth_store.hpp"
#include "url_shortener/analytics/identity_hasher.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"
#include "url_shortener/fingerprint/risk_score.hpp"
#include "url_shortener/fingerprint/suspicion_analyzer.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/sql/sql_fingerprint_repository.hpp"
#include "url_shortener/storage/sql/sql_identity_schema.hpp"
#include "url_shortener/storage/sql/sql_ip_address_repository.hpp"
#include "url_shortener/storage/sql/sql_tracking_event_repository.hpp"
#include "url_shortener/storage/sql/sql_visitor_profile_repository.hpp"
#include "url_shortener/tracking/bounded_tracking_queue.hpp"
#include "url_shortener/tracking/tracking_ingest_worker.hpp"

using namespace url_shortener;
namespace fs = std::filesystem;

BOOST_AUTO_TEST_SUITE(tracking_flood_vs_admin_login)

BOOST_AUTO_TEST_CASE(admin_login_succeeds_under_tracking_flood)
{
    const fs::path dir = fs::temp_directory_path()
        / fs::path("urlshortener_admin27_"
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

    // Auth stack over the admin store's shared session (used only on this
    // thread). Create one admin user.
    UserCredentialsRepository users {store.session()};
    AuthSessionRepository sessions {store.session()};
    PasswordHasher hasher;
    TokenGenerator tokengen;
    AuthAuditLogRepository audit {store.session()};
    AuthBrokerService broker {
        users, sessions, hasher, tokengen, audit, std::chrono::hours(8)};
    users.createUser("admin", hasher.hashPassword("secret"), ControlSet::Admin);

    long long audit_before = 0;
    store.session() << "SELECT COUNT(*) FROM auth_audit_log",
        soci::into(audit_before);

    // Tracking worker over its OWN writer-dedicated connections (short
    // busy_timeout), exactly as main.cpp wires it.
    storage::sql::SqlVisitorProfileRepository w_visitors {db_path, 250};
    storage::sql::SqlFingerprintRepository w_fingerprints {db_path, 250};
    storage::sql::SqlIpAddressRepository w_ips {db_path, 250};
    storage::sql::SqlTrackingEventRepository w_events {db_path, 250};
    analytics::IdentityHasher id_hasher {"admin27-identity-salt"};
    fingerprint::FingerprintNormalizer normalizer;
    fingerprint::SuspicionAnalyzer analyzer {fingerprint::RiskThresholds {}};
    tracking_test::FakeLinkStore links;
    links.addLive("live", "link-1");
    ManualClock clock {std::chrono::system_clock::from_time_t(1700000000)};
    tracking::BoundedTrackingQueue queue {512};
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
                                           32,
                                           std::chrono::milliseconds(5)};
    worker.start();

    // Producer: saturate the queue continuously from another thread.
    std::atomic<bool> flooding {true};
    std::atomic<int> counter {0};
    std::thread producer(
        [&]
        {
            while (flooding.load()) {
                const int n = counter.fetch_add(1);
                queue.try_enqueue(tracking_test::makeItem(
                    "live",
                    "thumbmark",
                    tracking_test::makePayload("fp-vis-" + std::to_string(n),
                                               "fp-print-" + std::to_string(n)),
                    "203.0.113.5"));
            }
        });

    // Under the flood, perform several admin logins. Each must succeed within a
    // bounded time (well under the 5s session busy_timeout).
    int ok_logins = 0;
    long long worst_login_ms = 0;
    for (int i = 0; i < 5; ++i) {
        const auto start = std::chrono::steady_clock::now();
        const CreateSessionResult r = broker.createSession("admin", "secret");
        const long long elapsed_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start)
                .count();
        worst_login_ms = std::max(worst_login_ms, elapsed_ms);
        BOOST_TEST(r.ok);
        BOOST_TEST(elapsed_ms < 5000);
        if (r.ok) {
            ++ok_logins;
        }
    }
    // Emitted so the flood-survival proof (admin__27 run repeatedly) can report
    // the worst login latency observed under contention; well under the 5 s
    // session busy_timeout proves the inter-batch yield left a lock window.
    BOOST_TEST_MESSAGE("admin27 worst_login_ms=" << worst_login_ms);

    flooding.store(false);
    producer.join();
    worker.stop();

    BOOST_TEST(ok_logins == 5);

    // Every successful login appended an auth_audit_log row that persisted even
    // while tracking was flooding the shared file.
    long long audit_after = 0;
    store.session() << "SELECT COUNT(*) FROM auth_audit_log",
        soci::into(audit_after);
    BOOST_TEST(audit_after >= audit_before + ok_logins);

    fs::remove_all(dir);
}

BOOST_AUTO_TEST_SUITE_END()
