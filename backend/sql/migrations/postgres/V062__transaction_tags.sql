-- V062: Transaction tags join table - link tags to investment transactions

CREATE TABLE IF NOT EXISTS transaction_tags (
    transaction_id INTEGER NOT NULL REFERENCES transactions(id) ON DELETE CASCADE,
    tag_id         INTEGER NOT NULL REFERENCES tags(id) ON DELETE CASCADE,
    user_id        INTEGER NOT NULL REFERENCES users(id),
    ledger_id      INTEGER NOT NULL DEFAULT 1,
    created_at     TEXT NOT NULL DEFAULT TO_CHAR(NOW() AT TIME ZONE 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS"Z"'),
    PRIMARY KEY (transaction_id, tag_id)
);
CREATE INDEX IF NOT EXISTS idx_tx_tags_tag ON transaction_tags(tag_id);
CREATE INDEX IF NOT EXISTS idx_tx_tags_user ON transaction_tags(user_id, ledger_id);
