-- PostgreSQL admin identity migration 008 (ADR 0004 §10/§12, Task 06.0).
--
-- Adds the `current_risk_reasons` column to the `fingerprint` summary row so the
-- SuspicionAnalyzer's reason codes are persisted alongside the current score and
-- level and returned by `fingerprint.get` as `risk_reasons[]` (Task 06.0 defect:
-- the handler previously wrote a literal empty array and the worker dropped the
-- analyzer's reasons).
--
-- The column stores a COMPACT, COMMA-SEPARATED list of the fixed 16 snake_case
-- `RiskReason` codes; written ONLY by Task 06.0's tracking pipeline from analyzer
-- output (never settable by a client field, T-180). Holds no hash/raw identifier,
-- so it stays EXPLICITLY OUT of the db.tables / db.rows allowlist.
--
-- Applied by PostgresMigrationRunner (all-or-nothing). Kept in sync with
-- SqlIdentitySchema::Bootstrap and the SQLite 008_fingerprint_risk_reasons.sql
-- reference. Do NOT rewrite 007_admin_identity.up.sql.

ALTER TABLE fingerprint
    ADD COLUMN IF NOT EXISTS current_risk_reasons TEXT NOT NULL DEFAULT '';
