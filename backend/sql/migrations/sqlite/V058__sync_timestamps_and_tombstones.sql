-- V058: 增量同步 updated_at 字段与删除墓碑表 sync_tombstones (SQLite)

ALTER TABLE categories ADD COLUMN updated_at TEXT;
ALTER TABLE tags ADD COLUMN updated_at TEXT;
ALTER TABLE transactions ADD COLUMN updated_at TEXT;

UPDATE categories SET updated_at = CURRENT_TIMESTAMP WHERE updated_at IS NULL;
UPDATE tags SET updated_at = CURRENT_TIMESTAMP WHERE updated_at IS NULL;
UPDATE transactions SET updated_at = CURRENT_TIMESTAMP WHERE updated_at IS NULL;

CREATE TABLE IF NOT EXISTS sync_tombstones (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id INTEGER NOT NULL DEFAULT 0,
    table_name TEXT NOT NULL,
    record_id INTEGER NOT NULL,
    deleted_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_sync_tombstones_scope_time
    ON sync_tombstones(user_id, ledger_id, deleted_at);

CREATE INDEX IF NOT EXISTS idx_sync_tombstones_table_rec
    ON sync_tombstones(table_name, record_id);
