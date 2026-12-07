-- SQLite-compatible admin identity + tracking migration (ADR 0004 §12, Task 05.0).
--
-- The hash-only identity graph: per-visitor / per-fingerprint / per-IP summaries
-- and the tracking_event join that links a (slug, visitor, fingerprint, ip, risk)
-- tuple at a timestamp. Written ONLY by Task 06.0's public tracking handler; read
-- only through the typed, masked visitor.* / fingerprint.* / ip.* commands. The
-- redirect fast path is untouched (click_events stays the hot-path record).
--
-- All six tables are EXPLICITLY OUT of the db.tables / db.rows allowlist (which
-- stays links, click_events, jobs) and no identity ITableSource is ever
-- registered: they hold HMAC join keys and are re-identifiable PII on a salt
-- leak. Every `id` is an opaque, random (NOT hash-derived) 32-hex surrogate; the
-- `*_hash` columns are server-side HMAC join keys that never leave the server.
-- `ip_coarse` is the coarse display network (IPv4 /24, IPv6 /48); no raw address
-- is stored anywhere. current_risk_* / *_count / signal_value_bounded are written
-- only by Task 06.0's tracking pipeline and are never settable through a command.
--
-- The authoritative runtime DDL lives in SqlIdentitySchema::Bootstrap (the single
-- owner; the four identity repositories do NOT each bootstrap), mirroring
-- SqlAdminAuditRepository::Bootstrap / 006_admin_audit_log.sql; this file is the
-- normative numbered-migration reference and must stay in sync. All DDL is
-- idempotent (IF NOT EXISTS) and applied atomically in one transaction.

CREATE TABLE IF NOT EXISTS visitor_profile (
    id                          TEXT PRIMARY KEY,
    primary_fingerprint_id      TEXT NULL,
    first_seen_at               INTEGER NOT NULL DEFAULT 0,
    last_seen_at                INTEGER NOT NULL DEFAULT 0,
    redirect_count              INTEGER NOT NULL DEFAULT 0,
    known_fingerprint_count     INTEGER NOT NULL DEFAULT 0,
    known_ip_count              INTEGER NOT NULL DEFAULT 0,
    regeneration_attempt_count  INTEGER NOT NULL DEFAULT 0,
    current_risk_score          INTEGER NOT NULL DEFAULT 0,
    current_risk_level          TEXT NOT NULL DEFAULT 'low'
);

CREATE INDEX IF NOT EXISTS idx_visitor_profile_last_seen
    ON visitor_profile(last_seen_at);
CREATE INDEX IF NOT EXISTS idx_visitor_profile_risk_last_seen
    ON visitor_profile(current_risk_level, last_seen_at);

CREATE TABLE IF NOT EXISTS fingerprint (
    id                  TEXT PRIMARY KEY,
    visitor_profile_id  TEXT NULL,
    provider            TEXT NOT NULL DEFAULT '',
    fingerprint_hash    TEXT NOT NULL,
    visitor_id_hash     TEXT NOT NULL DEFAULT '',
    confidence          REAL NOT NULL DEFAULT 0,
    first_seen_at       INTEGER NOT NULL DEFAULT 0,
    last_seen_at        INTEGER NOT NULL DEFAULT 0,
    redirect_count      INTEGER NOT NULL DEFAULT 0,
    current_risk_score  INTEGER NOT NULL DEFAULT 0,
    current_risk_level  TEXT NOT NULL DEFAULT 'low'
);

CREATE UNIQUE INDEX IF NOT EXISTS idx_fingerprint_hash
    ON fingerprint(fingerprint_hash);
CREATE INDEX IF NOT EXISTS idx_fingerprint_visitor
    ON fingerprint(visitor_profile_id);

CREATE TABLE IF NOT EXISTS fingerprint_signal (
    id                      TEXT PRIMARY KEY,
    fingerprint_id          TEXT NOT NULL,
    signal_name             TEXT NOT NULL,
    signal_value_bounded    TEXT NOT NULL DEFAULT '',
    created_at              INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_fingerprint_signal_fingerprint
    ON fingerprint_signal(fingerprint_id);

CREATE TABLE IF NOT EXISTS fingerprint_regeneration_event (
    id                  TEXT PRIMARY KEY,
    visitor_profile_id  TEXT NOT NULL,
    fingerprint_id      TEXT NULL,
    occurred_at         INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_fingerprint_regen_visitor_occurred
    ON fingerprint_regeneration_event(visitor_profile_id, occurred_at);

CREATE TABLE IF NOT EXISTS ip_address (
    id                  TEXT PRIMARY KEY,
    ip_hash             TEXT NOT NULL,
    ip_coarse           TEXT NOT NULL DEFAULT '',
    first_seen_at       INTEGER NOT NULL DEFAULT 0,
    last_seen_at        INTEGER NOT NULL DEFAULT 0,
    redirect_count      INTEGER NOT NULL DEFAULT 0,
    current_risk_score  INTEGER NOT NULL DEFAULT 0,
    current_risk_level  TEXT NOT NULL DEFAULT 'low'
);

CREATE UNIQUE INDEX IF NOT EXISTS idx_ip_address_hash
    ON ip_address(ip_hash);
CREATE INDEX IF NOT EXISTS idx_ip_address_last_seen
    ON ip_address(last_seen_at);

CREATE TABLE IF NOT EXISTS tracking_event (
    id                  TEXT PRIMARY KEY,
    slug                TEXT NOT NULL DEFAULT '',
    link_id             TEXT NOT NULL DEFAULT '',
    visitor_profile_id  TEXT NULL,
    fingerprint_id      TEXT NULL,
    ip_id               TEXT NULL,
    risk_score          INTEGER NOT NULL DEFAULT 0,
    risk_level          TEXT NOT NULL DEFAULT 'low',
    referrer_bounded    TEXT NOT NULL DEFAULT '',
    occurred_at         INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_tracking_event_slug_occurred
    ON tracking_event(slug, occurred_at);
CREATE INDEX IF NOT EXISTS idx_tracking_event_visitor_occurred
    ON tracking_event(visitor_profile_id, occurred_at);
CREATE INDEX IF NOT EXISTS idx_tracking_event_fingerprint_occurred
    ON tracking_event(fingerprint_id, occurred_at);
CREATE INDEX IF NOT EXISTS idx_tracking_event_ip_occurred
    ON tracking_event(ip_id, occurred_at);
CREATE INDEX IF NOT EXISTS idx_tracking_event_risk_occurred
    ON tracking_event(risk_level, occurred_at);
