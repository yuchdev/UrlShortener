-- PostgreSQL down migration for 007_admin_identity (ADR 0004 §12, Task 05.0).
--
-- Cleanly drops all six identity/tracking tables (and their indexes, dropped
-- with the table). Ordered so a future FK addition would not block the drop.

DROP TABLE IF EXISTS tracking_event;
DROP TABLE IF EXISTS fingerprint_regeneration_event;
DROP TABLE IF EXISTS fingerprint_signal;
DROP TABLE IF EXISTS fingerprint;
DROP TABLE IF EXISTS ip_address;
DROP TABLE IF EXISTS visitor_profile;
