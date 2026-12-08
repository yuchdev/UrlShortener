#define BOOST_TEST_MODULE admin_export_job_registry
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/export_job_registry.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/security/control_set.hpp"

using url_shortener::admin::TerminalAuditGuard;

// Test type: unit (the admin-transport export-job ownership side table, D3 +
//   D4, as amended by the Task 08.0 ruling, status.md 2026-12-05).
// Scenario: ownership is the console USER PRINCIPAL, not the session — a new
//   session of the same user still reads the job; the recorded permission is
//   re-checked against the reader's CURRENT role (a User cannot read a `write`
//   result even as owner); every refusal reason — unknown id, foreign
//   principal, insufficient role — collapses to one indistinguishable `denied`
//   (so the route answers one uniform 404, no existence oracle); the table
//   evicts oldest-first at k_max_entries (T-219/T-230); and the three-state
//   terminal-audit latch writes the completion/failure row exactly once per job
//   and only AFTER a successful append — a failed append leaves it un-claimed
//   so the next read retries (D4, close-review L1).
// Boundaries: empty id ignored, read vs write required permission, Admin vs
//   User role, owner vs foreign principal, eviction over the retention cap,
//   claim vs concurrent-writing vs already-written latch states, failed-append
//   retry, stray/double settle, and the RAII TerminalAuditGuard settling the
//   latch (revert on an unmarked/false destruction, `written` on marked-true)
//   so a throw between claim and append never pins the latch (close-review N2).
// On failure first check: export_job_registry.cpp (authorize principal/role
//   logic, record eviction order, beginTerminalAudit/settleTerminalAudit latch,
//   TerminalAuditGuard destructor in export_job_registry.hpp).

using url_shortener::admin::ExportJobRegistry;
using url_shortener::admin::ExportResultAccess;
using url_shortener::admin::TerminalAuditClaim;
using url_shortener::commands::Permission;

BOOST_AUTO_TEST_CASE(unknown_id_is_denied)
{
    ExportJobRegistry registry;
    BOOST_TEST((registry.authorize("j-999", ControlSet::Admin, "alice")
                == ExportResultAccess::denied));
}

BOOST_AUTO_TEST_CASE(owner_principal_with_satisfying_role_is_allowed)
{
    ExportJobRegistry registry;
    registry.record("j-1", "export.analytics", Permission::read, "alice");
    BOOST_TEST((registry.authorize("j-1", ControlSet::User, "alice")
                == ExportResultAccess::allowed));
    BOOST_TEST((registry.authorize("j-1", ControlSet::Admin, "alice")
                == ExportResultAccess::allowed));
}

BOOST_AUTO_TEST_CASE(same_user_new_session_still_reads_its_own_job)
{
    // Ownership keys on the principal, not a session id: the registry has no
    // session concept, so the same principal reading again (what a fresh
    // sign-in produces) is unconditionally the owner.
    ExportJobRegistry registry;
    registry.record("j-sess", "export.analytics", Permission::read, "alice");
    BOOST_TEST((registry.authorize("j-sess", ControlSet::Admin, "alice")
                == ExportResultAccess::allowed));
}

BOOST_AUTO_TEST_CASE(foreign_principal_is_denied)
{
    ExportJobRegistry registry;
    registry.record("j-2", "export.analytics", Permission::read, "alice");
    BOOST_TEST((registry.authorize("j-2", ControlSet::Admin, "bob")
                == ExportResultAccess::denied));
}

BOOST_AUTO_TEST_CASE(empty_principal_is_denied)
{
    ExportJobRegistry registry;
    registry.record("j-2e", "export.analytics", Permission::read, "alice");
    BOOST_TEST((registry.authorize("j-2e", ControlSet::Admin, "")
                == ExportResultAccess::denied));
}

BOOST_AUTO_TEST_CASE(write_job_not_readable_by_user_role_even_as_owner)
{
    ExportJobRegistry registry;
    registry.record("j-3", "export.events", Permission::write, "alice");
    // Owner principal, but a demotion to User no longer satisfies `write`.
    BOOST_TEST((registry.authorize("j-3", ControlSet::User, "alice")
                == ExportResultAccess::denied));
    BOOST_TEST((registry.authorize("j-3", ControlSet::Admin, "alice")
                == ExportResultAccess::allowed));
}

BOOST_AUTO_TEST_CASE(unknown_foreign_and_insufficient_all_look_identical)
{
    // The three refusal reasons the route must answer identically (one 404).
    ExportJobRegistry registry;
    registry.record("j-raw", "export.events", Permission::write, "alice");
    const ExportResultAccess unknown =
        registry.authorize("j-999", ControlSet::Admin, "alice");
    const ExportResultAccess foreign =
        registry.authorize("j-raw", ControlSet::Admin, "bob");
    const ExportResultAccess insufficient =
        registry.authorize("j-raw", ControlSet::User, "alice");
    BOOST_TEST((unknown == ExportResultAccess::denied));
    BOOST_TEST((unknown == foreign));
    BOOST_TEST((foreign == insufficient));
}

BOOST_AUTO_TEST_CASE(empty_id_is_ignored)
{
    ExportJobRegistry registry;
    registry.record("", "export.analytics", Permission::read, "alice");
    BOOST_TEST(registry.size() == 0u);
}

BOOST_AUTO_TEST_CASE(terminal_audit_latch_fires_once_after_success)
{
    ExportJobRegistry registry;
    registry.record("j-aud", "export.analytics", Permission::read, "alice");
    std::string command;
    // First terminal observation claims the write and yields the command name.
    BOOST_TEST((registry.beginTerminalAudit("j-aud", &command)
                == TerminalAuditClaim::claimed));
    BOOST_TEST(command == "export.analytics");
    // While the append is in flight (claimed, not yet settled), a concurrent
    // reader must fail closed rather than duplicate the row.
    std::string again = "unchanged";
    BOOST_TEST((registry.beginTerminalAudit("j-aud", &again)
                == TerminalAuditClaim::writing));
    BOOST_TEST(again == "unchanged");
    // Settle on a successful append: the row is now durable, later polls skip
    // it.
    registry.settleTerminalAudit("j-aud", true);
    BOOST_TEST((registry.beginTerminalAudit("j-aud", &again)
                == TerminalAuditClaim::already_written));
    BOOST_TEST(again == "unchanged");
    // An unknown id never claims the latch.
    BOOST_TEST((registry.beginTerminalAudit("j-nope", &again)
                == TerminalAuditClaim::unknown));
}

BOOST_AUTO_TEST_CASE(failed_append_leaves_latch_unclaimed_for_retry)
{
    // The L1 fix: a claimed write that fails to append must NOT consume the
    // latch — the next read re-claims and retries so the row is never lost.
    ExportJobRegistry registry;
    registry.record("j-retry", "export.events", Permission::write, "alice");
    std::string command;
    BOOST_TEST((registry.beginTerminalAudit("j-retry", &command)
                == TerminalAuditClaim::claimed));
    BOOST_TEST(command == "export.events");
    // Append failed: revert the latch to its unclaimed state.
    registry.settleTerminalAudit("j-retry", false);
    // The retry re-claims the write (the row is still owed).
    std::string command2;
    BOOST_TEST((registry.beginTerminalAudit("j-retry", &command2)
                == TerminalAuditClaim::claimed));
    BOOST_TEST(command2 == "export.events");
    // This time the append succeeds -> written, no further writes.
    registry.settleTerminalAudit("j-retry", true);
    std::string command3;
    BOOST_TEST((registry.beginTerminalAudit("j-retry", &command3)
                == TerminalAuditClaim::already_written));
}

BOOST_AUTO_TEST_CASE(guard_reverts_latch_when_not_marked_appended)
{
    // Close-review N2: an exception between the claim and the append (the guard
    // destructs without markAppended) must revert the latch to its unclaimed
    // state so the owner's next read re-claims and retries — never a permanent
    // `writing` pin (permanent 503 for that job).
    ExportJobRegistry registry;
    registry.record("j-guard", "export.events", Permission::write, "alice");
    std::string command;
    BOOST_TEST((registry.beginTerminalAudit("j-guard", &command)
                == TerminalAuditClaim::claimed));
    {
        // The guard models the claimed-write scope; leaving it WITHOUT
        // markAppended is exactly what a throw during row build/append does.
        TerminalAuditGuard guard(registry, "j-guard");
        (void)guard;
    }
    // Reverted to `none`: the retry re-claims the still-owed write.
    std::string command2;
    BOOST_TEST((registry.beginTerminalAudit("j-guard", &command2)
                == TerminalAuditClaim::claimed));
}

BOOST_AUTO_TEST_CASE(guard_settles_written_when_marked_appended)
{
    // On the normal path the guard carries the append's success to the latch:
    // markAppended(true) advances `writing -> written`, so later polls skip it.
    ExportJobRegistry registry;
    registry.record(
        "j-guard-ok", "export.analytics", Permission::read, "alice");
    std::string command;
    BOOST_TEST((registry.beginTerminalAudit("j-guard-ok", &command)
                == TerminalAuditClaim::claimed));
    {
        TerminalAuditGuard guard(registry, "j-guard-ok");
        guard.markAppended(true);
    }
    std::string command2;
    BOOST_TEST((registry.beginTerminalAudit("j-guard-ok", &command2)
                == TerminalAuditClaim::already_written));
}

BOOST_AUTO_TEST_CASE(guard_marked_false_reverts_for_retry)
{
    // A reported append failure (markAppended(false)) reverts the latch,
    // matching the explicit settleTerminalAudit(false) L1 behaviour.
    ExportJobRegistry registry;
    registry.record("j-guard-f", "export.events", Permission::write, "alice");
    std::string command;
    BOOST_TEST((registry.beginTerminalAudit("j-guard-f", &command)
                == TerminalAuditClaim::claimed));
    {
        TerminalAuditGuard guard(registry, "j-guard-f");
        guard.markAppended(false);
    }
    std::string command2;
    BOOST_TEST((registry.beginTerminalAudit("j-guard-f", &command2)
                == TerminalAuditClaim::claimed));
}

BOOST_AUTO_TEST_CASE(settle_is_noop_unless_mid_write)
{
    // A stray or double settle cannot corrupt the latch state.
    ExportJobRegistry registry;
    registry.record("j-s", "export.analytics", Permission::read, "alice");
    std::string command;
    // Settling while in `none` does nothing: the row is still owed.
    registry.settleTerminalAudit("j-s", true);
    BOOST_TEST((registry.beginTerminalAudit("j-s", &command)
                == TerminalAuditClaim::claimed));
    registry.settleTerminalAudit("j-s", true);  // -> written
    // A second settle after `written` cannot revert it.
    registry.settleTerminalAudit("j-s", false);
    BOOST_TEST((registry.beginTerminalAudit("j-s", &command)
                == TerminalAuditClaim::already_written));
    // Settling an unknown id is a harmless no-op.
    registry.settleTerminalAudit("j-unknown", true);
    registry.settleTerminalAudit("j-unknown", false);
}

BOOST_AUTO_TEST_CASE(table_evicts_oldest_first_at_capacity)
{
    ExportJobRegistry registry;
    const std::size_t cap = ExportJobRegistry::k_max_entries;
    for (std::size_t i = 0; i < cap + 10; ++i) {
        registry.record("j-" + std::to_string(i),
                        "export.analytics",
                        Permission::read,
                        "alice");
    }
    BOOST_TEST(registry.size() == cap);
    // The 10 oldest ids were evicted -> denied.
    BOOST_TEST((registry.authorize("j-0", ControlSet::Admin, "alice")
                == ExportResultAccess::denied));
    BOOST_TEST((registry.authorize("j-9", ControlSet::Admin, "alice")
                == ExportResultAccess::denied));
    // A recent id is still present.
    BOOST_TEST((registry.authorize(
                    "j-" + std::to_string(cap + 9), ControlSet::Admin, "alice")
                == ExportResultAccess::allowed));
}
