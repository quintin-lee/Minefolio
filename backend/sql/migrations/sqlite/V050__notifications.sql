-- V050: 站内消息中心 (SQLite)

CREATE TABLE IF NOT EXISTS notifications (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id     INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id   INTEGER NOT NULL DEFAULT 0,
    category    TEXT NOT NULL DEFAULT 'system',
    severity    TEXT NOT NULL DEFAULT 'info',
    title       TEXT NOT NULL,
    content     TEXT NOT NULL DEFAULT '',
    action_url  TEXT NOT NULL DEFAULT '',
    dedup_key   TEXT NOT NULL DEFAULT '',
    is_read     INTEGER NOT NULL DEFAULT 0,
    read_at     TIMESTAMP,
    created_at  TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_notifications_user_read_created
    ON notifications(user_id, is_read, created_at DESC);

CREATE INDEX IF NOT EXISTS idx_notifications_user_category_created
    ON notifications(user_id, category, created_at DESC);

CREATE UNIQUE INDEX IF NOT EXISTS idx_notifications_user_dedup
    ON notifications(user_id, dedup_key) WHERE dedup_key != '';
