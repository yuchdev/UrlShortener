-- SQLite-compatible admin audit-log migration (ADR 0004 §8/§12).
--
-- The one unified admin audit trail, fed by the command audit sink
-- (admin::PersistentAuditSink, one row per mutating command) and by the admin
-- transport (login/logout/denied events). Read back only through the typed
-- audit.list command (Task 07.0).
--
-- This table is EXPLICITLY OUT of the db.tables / db.rows allowlist (which
-- stays links, click_events, jobs): it holds auth-adjacent data. Secrets and
-- argument values never appear in any row (contract C6/C7). occurred_at is
-- stored as epoch seconds (INTEGER); source_ip_hash is an HMAC of the peer,
-- never a raw IP.
--
-- The authoritative runtime DDL lives in SqlAdminAuditRepository::Bootstrap
-- (self-bootstrapping repo convention, mirroring SqlClickEventRepository); this
-- file is the normative numbered-migration reference and must stay in sync.

-- `seq` is a per-table monotonic insertion counter (assigned MAX(seq)+1 by the
-- repository on INSERT, never by a caller). It is the stable newest-first
-- tie-break for rows that share one occurred_at second, since the opaque random
-- `id` carries no insertion order. On an admin DB created before this column
-- existed, SqlAdminAuditRepository::Bootstrap adds it additively (seq = 0 for
-- pre-existing rows, which then fall back to the id DESC final tie-break).
CREATE TABLE IF NOT EXISTS admin_audit_log (
    id             TEXT PRIMARY KEY,
    occurred_at    INTEGER NOT NULL,
    console_user   TEXT NOT NULL,
    transport      TEXT NOT NULL,
    action         TEXT NOT NULL,
    target_type    TEXT NULL,
    target_id      TEXT NOT NULL,
    source_ip_hash TEXT NULL,
    result         TEXT NOT NULL,
    request_id     TEXT NULL,
    metadata_json  TEXT NULL,
    seq            INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_admin_audit_occurred_at
    ON admin_audit_log(occurred_at);

CREATE INDEX IF NOT EXISTS idx_admin_audit_occurred_seq
    ON admin_audit_log(occurred_at, seq);

-- Single-column index on seq so the per-append MAX(seq) is index-backed
-- (O(log n)), not an unindexed full-table scan, under tracking-driven write
-- pressure on the shared admin_auth.db (Task 06.0 subtask 06 chore; D5/T-207).
CREATE INDEX IF NOT EXISTS idx_admin_audit_seq
    ON admin_audit_log(seq);

CREATE INDEX IF NOT EXISTS idx_admin_audit_console_user
    ON admin_audit_log(console_user);

CREATE INDEX IF NOT EXISTS idx_admin_audit_action
    ON admin_audit_log(action);
