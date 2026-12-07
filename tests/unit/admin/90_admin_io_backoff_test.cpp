#define BOOST_TEST_MODULE admin_io_backoff
#include <boost/test/unit_test.hpp>

#include <chrono>

#include "url_shortener/http/admin_io_backoff.hpp"

// Test type: unit (the admin io resume-loop backoff policy as a pure function,
//   close-review R2-N2).
// Scenario: after an exception escapes the admin io_context run loop it sleeps a
//   bounded geometric backoff before re-entering run(); a run() that lasted a
//   quiet period resets the backoff. The policy must double from the minimum to
//   a cap and must never spin (never return 0 on a throw).
// Boundaries: first throw (prev 0), doubling, saturation at the cap, reset on a
//   long-running run(), reset boundary exactly at reset_after.
// On failure first check: nextAdminIoBackoff in
//   include/url_shortener/http/admin_io_backoff.hpp and the resume loop in
//   src/http/admin_http_server.cpp (AdminHttpServer::run).

using namespace std::chrono;
using url_shortener::AdminIoBackoffConfig;
using url_shortener::nextAdminIoBackoff;

namespace
{
// A short-tailed config so the arithmetic is easy to read: 10 ms -> 1000 ms cap,
// reset after 5000 ms of quiet run().
constexpr AdminIoBackoffConfig cfg {milliseconds(10), milliseconds(1000),
                                    milliseconds(5000)};
}  // namespace

BOOST_AUTO_TEST_CASE(first_throw_starts_at_the_minimum)
{
    // prev == 0 (before any throw) and a short run() -> the minimum, never 0
    // (a 0 delay would spin the core, the exact R2-N2 concern).
    BOOST_TEST(nextAdminIoBackoff(milliseconds(0), milliseconds(1), cfg).count()
               == 10);
}

BOOST_AUTO_TEST_CASE(doubles_up_to_the_cap)
{
    BOOST_TEST(nextAdminIoBackoff(milliseconds(10), milliseconds(1), cfg).count()
               == 20);
    BOOST_TEST(nextAdminIoBackoff(milliseconds(20), milliseconds(1), cfg).count()
               == 40);
    BOOST_TEST(nextAdminIoBackoff(milliseconds(500), milliseconds(1), cfg).count()
               == 1000);
}

BOOST_AUTO_TEST_CASE(saturates_at_the_cap)
{
    // Already at the cap -> stays at the cap (doubling would overshoot).
    BOOST_TEST(
        nextAdminIoBackoff(milliseconds(1000), milliseconds(1), cfg).count()
        == 1000);
    // Even a prev above the cap clamps down to the cap, never higher.
    BOOST_TEST(
        nextAdminIoBackoff(milliseconds(4000), milliseconds(1), cfg).count()
        == 1000);
}

BOOST_AUTO_TEST_CASE(resets_after_a_quiet_run)
{
    // run() lasted at/over reset_after before throwing: the prior fault is
    // treated as resolved and the backoff resets to the minimum.
    BOOST_TEST(
        nextAdminIoBackoff(milliseconds(1000), milliseconds(5000), cfg).count()
        == 10);
    BOOST_TEST(
        nextAdminIoBackoff(milliseconds(1000), milliseconds(9999), cfg).count()
        == 10);
}

BOOST_AUTO_TEST_CASE(just_below_reset_still_doubles)
{
    // A run() just under reset_after is still "contended": keep doubling.
    BOOST_TEST(
        nextAdminIoBackoff(milliseconds(40), milliseconds(4999), cfg).count()
        == 80);
}

BOOST_AUTO_TEST_CASE(shipped_defaults_are_bounded_and_nonzero)
{
    // The default config a production admin thread uses: a persistent fault
    // settles to at most one retry per ~1 s, and the first delay is a few ms,
    // never 0.
    const AdminIoBackoffConfig def;
    BOOST_TEST(def.min_delay.count() > 0);
    BOOST_TEST(def.max_delay.count() <= 1000);
    BOOST_TEST(nextAdminIoBackoff(milliseconds(0), milliseconds(0), def).count()
               == def.min_delay.count());
    // Repeated immediate throws saturate at the cap, not unbounded growth.
    milliseconds d {0};
    for (int i = 0; i < 20; ++i) {
        d = nextAdminIoBackoff(d, milliseconds(0), def);
    }
    BOOST_TEST(d.count() == def.max_delay.count());
}
