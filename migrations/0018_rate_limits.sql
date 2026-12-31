-- 0018_rate_limits.sql — SEC-025: shared, persistent login throttle state.
--
-- The in-memory per-process rate-limit/lockout maps in AuthService do not work
-- across multiple server instances.  This table stores per-key counters so
-- every instance enforces the same limits.

BEGIN;

CREATE TABLE IF NOT EXISTS rate_limits (
    bucket_key  TEXT        NOT NULL,
    bucket_kind TEXT        NOT NULL,   -- 'ip_login' | 'user_login'
    count       INT         NOT NULL DEFAULT 0,
    window_start TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    locked_until TIMESTAMPTZ,
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    PRIMARY KEY (bucket_key, bucket_kind)
);

CREATE INDEX IF NOT EXISTS rate_limits_updated_idx ON rate_limits (updated_at);

INSERT INTO schema_migrations (version) VALUES ('0018_rate_limits')
    ON CONFLICT (version) DO NOTHING;

COMMIT;
