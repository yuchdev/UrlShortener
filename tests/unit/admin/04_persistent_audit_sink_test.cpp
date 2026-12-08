#define BOOST_TEST_MODULE admin_persistent_audit_sink_test
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/commands/audit.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/i_admin_audit_repository.hpp"

// Test type: unit (sink mapping + failure semantics, threat model R16/T-144).
// Scenario: a mutating command's AuditRecord maps to exactly one
//   AdminAuditRecord with no arg values; an append failure is counted and never
//   propagated; metadata_json is built with the sanctioned encoder and strips
//   control bytes.
// Boundaries: append returns false; append throws; transport event path.
// On failure first check: PersistentAuditSink::record mapping in
//   persistent_audit_sink.cpp.

using url_shortener::admin::PersistentAuditSink;
using url_shortener::commands::AuditRecord;
using url_shortener::storage::AdminAuditRecord;
using url_shortener::storage::IAdminAuditRepository;

namespace
{

/// Capturing fake: records every appended row and can be forced to fail/throw.
class FakeAuditRepo final : public IAdminAuditRepository
{
public:
    enum class Mode
    {
        ok,
        fail,
        throw_exception
    };

    bool append(const AdminAuditRecord& record, std::string* error) override
    {
        rows.push_back(record);
        if (mode == Mode::throw_exception) {
            throw std::runtime_error("boom");
        }
        if (mode == Mode::fail) {
            if (error != nullptr) {
                *error = "backend down";
            }
            return false;
        }
        return true;
    }

    bool query(const url_shortener::storage::AdminAuditQuery&,
               url_shortener::storage::AdminAuditPage*,
               std::string*) override
    {
        return false;
    }

    bool deleteOlderThan(std::int64_t,
                         std::size_t,
                         std::size_t* deleted,
                         std::string*) override
    {
        if (deleted != nullptr) {
            *deleted = 0;
        }
        return true;
    }

    std::vector<AdminAuditRecord> rows;
    Mode mode = Mode::ok;
};

AuditRecord commandRecord()
{
    AuditRecord r;
    r.principal = "admin-user";
    r.transport = "admin";
    r.command = "user.disable";
    r.target = "bob";
    r.outcome = "ok";
    return r;
}

}  // namespace

BOOST_AUTO_TEST_CASE(maps_command_record_exactly_once)
{
    FakeAuditRepo repo;
    PersistentAuditSink sink(repo,
                             url_shortener::observability::Logger("test"),
                             [] { return 1234LL; });

    sink.record(commandRecord());

    BOOST_REQUIRE_EQUAL(repo.rows.size(), 1U);
    const auto& row = repo.rows[0];
    BOOST_TEST(row.console_user == "admin-user");
    BOOST_TEST(row.transport == "admin");
    BOOST_TEST(row.action == "user.disable");
    BOOST_TEST(row.target_id == "bob");
    BOOST_TEST(row.result == "ok");
    BOOST_TEST(row.occurred_at == 1234);
    // Command rows carry none of the transport-only columns (no arg values,
    // no secrets, contract C6).
    BOOST_TEST(!row.source_ip_hash.has_value());
    BOOST_TEST(!row.request_id.has_value());
    BOOST_TEST(!row.target_type.has_value());
    // metadata_json records the supplied argument NAMES as `{"fields":[...]}`;
    // a record with no fields is the empty array (never null, never a value).
    BOOST_REQUIRE(row.metadata_json.has_value());
    BOOST_TEST(*row.metadata_json == "{\"fields\":[]}");
    BOOST_TEST(sink.failure_count() == 0U);
}

// The supplied argument NAMES (never values) are written to metadata_json as a
// sorted JSON array, so a disable is distinguishable from a tag edit (ruling
// a).
BOOST_AUTO_TEST_CASE(command_record_metadata_carries_field_names)
{
    FakeAuditRepo repo;
    PersistentAuditSink sink(repo,
                             url_shortener::observability::Logger("test"),
                             [] { return 1234LL; });

    AuditRecord r = commandRecord();
    r.fields = {"campaign", "tags"};  // already sorted by the registry
    sink.record(r);

    BOOST_REQUIRE_EQUAL(repo.rows.size(), 1U);
    BOOST_REQUIRE(repo.rows[0].metadata_json.has_value());
    BOOST_TEST(*repo.rows[0].metadata_json
               == "{\"fields\":[\"campaign\",\"tags\"]}");
}

BOOST_AUTO_TEST_CASE(append_failure_is_counted_not_propagated)
{
    FakeAuditRepo repo;
    repo.mode = FakeAuditRepo::Mode::fail;
    PersistentAuditSink sink(repo,
                             url_shortener::observability::Logger("test"));

    // Must not throw: the mutation already committed before record() runs.
    BOOST_CHECK_NO_THROW(sink.record(commandRecord()));
    BOOST_TEST(sink.failure_count() == 1U);
}

BOOST_AUTO_TEST_CASE(append_throw_is_swallowed_and_counted)
{
    FakeAuditRepo repo;
    repo.mode = FakeAuditRepo::Mode::throw_exception;
    PersistentAuditSink sink(repo,
                             url_shortener::observability::Logger("test"));

    BOOST_CHECK_NO_THROW(sink.record(commandRecord()));
    BOOST_TEST(sink.failure_count() == 1U);
}

BOOST_AUTO_TEST_CASE(transport_event_is_appended)
{
    FakeAuditRepo repo;
    PersistentAuditSink sink(repo,
                             url_shortener::observability::Logger("test"));

    AdminAuditRecord row;
    row.occurred_at = 42;
    row.console_user = "alice";
    row.transport = "admin";
    row.action = "login.success";
    row.result = "success";
    row.source_ip_hash = "deadbeef";
    sink.recordTransportEvent(row);

    BOOST_REQUIRE_EQUAL(repo.rows.size(), 1U);
    BOOST_TEST(repo.rows[0].action == "login.success");
    BOOST_TEST(repo.rows[0].source_ip_hash.value() == "deadbeef");
}

BOOST_AUTO_TEST_CASE(build_metadata_json_escapes_and_strips)
{
    const std::string json = PersistentAuditSink::buildMetadataJson(
        {{"reason", "deny\nied"}, {"count", "3"}});
    // Valid compact object, no raw control byte survives.
    BOOST_TEST(json.front() == '{');
    BOOST_TEST(json.back() == '}');
    for (char c : json) {
        BOOST_TEST(static_cast<unsigned char>(c) >= 0x20);
    }
    BOOST_TEST(json.find("\"reason\"") != std::string::npos);
    BOOST_TEST(json.find("\"count\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(empty_metadata_is_empty_object)
{
    BOOST_TEST(PersistentAuditSink::buildMetadataJson({}) == "{}");
}

BOOST_AUTO_TEST_CASE(bounded_event_is_deduped_per_window)
{
    FakeAuditRepo repo;
    PersistentAuditSink sink(repo,
                             url_shortener::observability::Logger("test"));

    AdminAuditRecord row;
    row.transport = "admin";
    row.action = "login.throttled";
    row.result = "rate_limited";
    row.occurred_at = 1000;  // bucket 1000/60 == 16

    // Many attempts in the same window with the same key -> at most one row.
    for (int i = 0; i < 10; ++i) {
        row.occurred_at = 1000 + i;  // still bucket 16 (1000..1009)/60
        sink.recordTransportEventBounded(row, "peerhash", 60);
    }
    BOOST_TEST(repo.rows.size() == 1U);

    // A later window (new bucket) emits again.
    row.occurred_at = 1000 + 60;  // bucket 17
    sink.recordTransportEventBounded(row, "peerhash", 60);
    BOOST_TEST(repo.rows.size() == 2U);

    // A different key emits independently in the same window.
    row.occurred_at = 1000 + 60;
    sink.recordTransportEventBounded(row, "otherpeer", 60);
    BOOST_TEST(repo.rows.size() == 3U);
}

// Review item 11: the dedup map is capped (k_dedup_cap == 4096) and flushed
// when exceeded, so a flood of many DISTINCT keys cannot grow it unboundedly or
// throw. Observable proof of the flush: a key emitted before the cap is reached
// emits AGAIN in the same window after the clear, which is impossible if its
// bucket were still remembered.
BOOST_AUTO_TEST_CASE(bounded_event_dedup_map_is_capped_and_flushes)
{
    FakeAuditRepo repo;
    PersistentAuditSink sink(repo,
                             url_shortener::observability::Logger("test"));

    AdminAuditRecord row;
    row.transport = "admin";
    row.action = "permission_denied";
    row.result = "not_authenticated";
    row.occurred_at = 1000;  // one fixed window bucket throughout (1000/60)

    // Emit well past the internal cap (4096) of DISTINCT keys in the same
    // window: each distinct key appends exactly once, and the map must stay
    // bounded (cleared past the cap) without throwing.
    const int n = 5000;
    BOOST_CHECK_NO_THROW({
        for (int i = 0; i < n; ++i) {
            sink.recordTransportEventBounded(
                row, "peer-" + std::to_string(i), 60);
        }
    });
    BOOST_TEST(repo.rows.size() == static_cast<std::size_t>(n));

    // "peer-0" was remembered at i == 0, then dropped by a later flush; it
    // emits again now in the same window -> proves the map was bounded, not
    // retained.
    const std::size_t before = repo.rows.size();
    sink.recordTransportEventBounded(row, "peer-0", 60);
    BOOST_TEST(repo.rows.size() == before + 1);
}
