-- 0019_batch_dedupe.sql — BUG-024: durable per-(run, batch_seq) dedupe.
--
-- The gRPC ingest dedupe set was in-memory per connection; a reconnect/replay
-- re-ingested already-persisted batches.  Record seen batch keys durably so a
-- replayed batch is acked without re-ingestion across connections/restarts.

BEGIN;

CREATE TABLE IF NOT EXISTS batch_dedupe (
    run_id     UUID    NOT NULL REFERENCES runs(id) ON DELETE CASCADE,
    batch_seq  BIGINT  NOT NULL,
    seen_at    TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    PRIMARY KEY (run_id, batch_seq)
);

INSERT INTO schema_migrations (version) VALUES ('0019_batch_dedupe')
    ON CONFLICT (version) DO NOTHING;

COMMIT;
