-- 0020_notification_user.sql — BUG-036: per-user notification scoping.
-- user_id NULL = broadcast/system notification; otherwise targeted to a user.
BEGIN;
ALTER TABLE notifications ADD COLUMN IF NOT EXISTS user_id UUID REFERENCES users(id) ON DELETE CASCADE;
CREATE INDEX IF NOT EXISTS notifications_user_idx ON notifications (user_id) WHERE user_id IS NOT NULL;
INSERT INTO schema_migrations (version) VALUES ('0020_notification_user') ON CONFLICT (version) DO NOTHING;
COMMIT;
