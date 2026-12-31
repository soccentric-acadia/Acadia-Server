-- 0023_migration_checksums.sql — BUG-103: store a checksum per applied migration
-- so editing an already-applied migration is detected at startup.
BEGIN;
ALTER TABLE schema_migrations ADD COLUMN IF NOT EXISTS checksum TEXT NOT NULL DEFAULT '';
INSERT INTO schema_migrations (version) VALUES ('0023_migration_checksums') ON CONFLICT (version) DO NOTHING;
COMMIT;
