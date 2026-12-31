-- 0022_boards_types.sql — BUG-090: use TIMESTAMPTZ and BIGINT for the boards
-- table instead of TEXT timestamps and 32-bit INTEGER counters.
BEGIN;
ALTER TABLE boards
    ALTER COLUMN last_seen_at  TYPE TIMESTAMPTZ USING NULLIF(last_seen_at,'')::timestamptz,
    ALTER COLUMN first_seen_at TYPE TIMESTAMPTZ USING NULLIF(first_seen_at,'')::timestamptz,
    ALTER COLUMN last_spool_bytes TYPE BIGINT,
    ALTER COLUMN last_spool_cap   TYPE BIGINT,
    ALTER COLUMN last_active_seq  TYPE BIGINT;
INSERT INTO schema_migrations (version) VALUES ('0022_boards_types') ON CONFLICT (version) DO NOTHING;
COMMIT;
