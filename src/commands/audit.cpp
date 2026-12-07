#include <string>
#include <utility>
#include <vector>

#include "url_shortener/commands/audit.hpp"

#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/core/utils.hpp"

namespace url_shortener::commands
{

std::string audit_field_names_json(const std::vector<std::string>& names)
{
    std::string out = "[";
    bool first = true;
    for (const std::string& name : names) {
        if (!first) {
            out += ",";
        }
        first = false;
        // jsonString escapes + quotes each name; the registry already filtered
        // every name to the `[a-z][a-z0-9_]*` grammar, so this is defense in
        // depth (and keeps the array well-formed regardless).
        out += jsonString(name);
    }
    out += "]";
    return out;
}

std::vector<observability::LogField> audit_fields(const AuditRecord& record)
{
    // Every value is routed through sanitize_error_message: it caps each field
    // to 128 bytes, replaces control characters (C0/DEL/C1, including NUL) and
    // invalid-UTF-8 bytes with '?', and never splits a multi-byte character
    // (threat model T-15/T-03). The `event` key/value is fixed text. The
    // `fields` value is the shared JSON-array rendering of the supplied
    // argument NAMES (never values), the same text the PersistentAuditSink
    // stores, so both sinks agree on one record (contract C6).
    return {
        observability::LogField {"event", "command_audit"},
        observability::LogField {"principal",
                                 sanitize_error_message(record.principal)},
        observability::LogField {"transport",
                                 sanitize_error_message(record.transport)},
        observability::LogField {"command",
                                 sanitize_error_message(record.command)},
        observability::LogField {"target",
                                 sanitize_error_message(record.target)},
        observability::LogField {"outcome",
                                 sanitize_error_message(record.outcome)},
        observability::LogField {"fields",
                                 audit_field_names_json(record.fields)},
    };
}

LoggerAuditSink::LoggerAuditSink(observability::Logger logger)
    : m_logger(std::move(logger))
{
}

void LoggerAuditSink::record(const AuditRecord& record) noexcept
{
    // noexcept contract (threat model T-14): a logging failure must never
    // propagate and alter the command response, so swallow everything.
    try {
        m_logger.info("command_audit", audit_fields(record));
    } catch (...) {
    }
}

}  // namespace url_shortener::commands
