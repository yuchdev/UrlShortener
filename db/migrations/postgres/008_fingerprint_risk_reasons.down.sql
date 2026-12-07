-- PostgreSQL down migration for 008_fingerprint_risk_reasons (Task 06.0).
--
-- Drops the `current_risk_reasons` column added by the up migration.

ALTER TABLE fingerprint
    DROP COLUMN IF EXISTS current_risk_reasons;
