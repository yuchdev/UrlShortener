-- Reverts 006_admin_audit_log.up.sql (ADR 0004 §8/§12).
DROP TABLE IF EXISTS admin_audit_log;
