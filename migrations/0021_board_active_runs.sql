-- 0021_board_active_runs.sql — BUG-054: track all active runs per board
-- (the boards table only had a single active_run_id column).
BEGIN;
CREATE TABLE IF NOT EXISTS board_active_runs (
    board_id       TEXT    NOT NULL,
    run_id         TEXT    NOT NULL,
    run_state      INTEGER NOT NULL DEFAULT 0,
    last_batch_seq BIGINT  NOT NULL DEFAULT 0,
    updated_at     TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    PRIMARY KEY (board_id, run_id)
);
INSERT INTO schema_migrations (version) VALUES ('0021_board_active_runs') ON CONFLICT (version) DO NOTHING;
COMMIT;
