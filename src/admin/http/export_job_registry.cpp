#include "url_shortener/admin/http/export_job_registry.hpp"

namespace url_shortener
{
namespace admin
{

void ExportJobRegistry::record(const std::string& job_id,
                               const std::string& command,
                               commands::Permission required_permission,
                               const std::string& owner_principal)
{
    if (job_id.empty()) {
        return;
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto existing = entries_.find(job_id);
    if (existing == entries_.end()) {
        order_.push_back(job_id);
    }
    Entry entry;
    entry.required_permission = required_permission;
    entry.owner_principal = owner_principal;
    entry.command = command;
    entry.terminal_audit = TerminalAuditState::none;
    entries_[job_id] = std::move(entry);

    // Oldest-first eviction, in step with the JobRunner's own record retention
    // (threat model T-230): once the table holds more than k_max_entries, drop
    // whole entries from the front of the insertion order (the oldest ids)
    // until it is back at the cap. order_ can briefly name an id no longer in
    // entries_ (a defensive re-record overwrites the map entry without moving
    // its order slot), so the erase of a missing id is a harmless no-op.
    while (order_.size() > k_max_entries) {
        const std::string oldest = order_.front();
        order_.pop_front();
        entries_.erase(oldest);
    }
}

ExportResultAccess ExportJobRegistry::authorize(
    const std::string& job_id,
    ControlSet control_set,
    const std::string& principal) const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(job_id);
    if (it == entries_.end()) {
        // Unknown or evicted: indistinguishable from a foreign/forbidden id so
        // the route answers one uniform 404 (no existence oracle, T-219).
        return ExportResultAccess::denied;
    }
    const Entry& entry = it->second;

    // The creating permission must be satisfied by the reader's CURRENT role: a
    // `write` result (raw-event export) requires `canWrite` (Admin), a `read`
    // result is satisfiable by any role. Re-checking the current role (not the
    // role captured at submit) revokes a raw-event result from a user demoted
    // to read-only after submitting it, keeping the write gate end to end.
    bool role_ok = false;
    switch (entry.required_permission) {
        case commands::Permission::read:
            role_ok = canRead(control_set);
            break;
        case commands::Permission::write:
            role_ok = canWrite(control_set);
            break;
        case commands::Permission::migrate:
            role_ok = canMigrate(control_set);
            break;
        case commands::Permission::manage_users:
            role_ok = canManageUsers(control_set);
            break;
    }

    // Ownership is the console USER principal, not the session: the same user
    // reading their own job from a new session is still the owner (signing in
    // again never orphans a running export).
    const bool owner_ok =
        !principal.empty() && entry.owner_principal == principal;

    if (role_ok && owner_ok) {
        return ExportResultAccess::allowed;
    }
    // Every refusal reason collapses to one indistinguishable answer.
    return ExportResultAccess::denied;
}

TerminalAuditClaim ExportJobRegistry::beginTerminalAudit(
    const std::string& job_id, std::string* command_out)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(job_id);
    if (it == entries_.end()) {
        return TerminalAuditClaim::unknown;
    }
    switch (it->second.terminal_audit) {
        case TerminalAuditState::written:
            return TerminalAuditClaim::already_written;
        case TerminalAuditState::writing:
            return TerminalAuditClaim::writing;
        case TerminalAuditState::none:
            break;
    }
    // Claim the write: advance none -> writing. The row is NOT yet considered
    // written — only settleTerminalAudit(true) advances to `written`, so a
    // failed append reverts to `none` and is retried on the next read (L1 fix).
    it->second.terminal_audit = TerminalAuditState::writing;
    if (command_out != nullptr) {
        *command_out = it->second.command;
    }
    return TerminalAuditClaim::claimed;
}

void ExportJobRegistry::settleTerminalAudit(const std::string& job_id,
                                            bool appended)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(job_id);
    if (it == entries_.end()) {
        return;  // evicted between begin and settle: nothing to settle
    }
    if (it->second.terminal_audit != TerminalAuditState::writing) {
        return;  // not mid-write: a stray/double settle cannot corrupt the
                 // state
    }
    it->second.terminal_audit =
        appended ? TerminalAuditState::written : TerminalAuditState::none;
}

std::size_t ExportJobRegistry::size() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

}  // namespace admin
}  // namespace url_shortener
