-- V044: 长期个人财务记忆与持久化月度预算上限 (SQLite)
CREATE TABLE IF NOT EXISTS ai_user_memories (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id    INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id  INTEGER NOT NULL DEFAULT 0,
    kind       TEXT NOT NULL CHECK (kind IN ('profile', 'preference', 'rule', 'fact')),
    memory_key TEXT NOT NULL,
    title      TEXT NOT NULL DEFAULT '',
    content    TEXT NOT NULL,
    source     TEXT NOT NULL DEFAULT 'user' CHECK (source IN ('user', 'ai')),
    pinned     INTEGER NOT NULL DEFAULT 0,
    enabled    INTEGER NOT NULL DEFAULT 1,
    created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, memory_key)
);

CREATE INDEX IF NOT EXISTS idx_ai_user_memories_lookup
    ON ai_user_memories(user_id, ledger_id, enabled, pinned, updated_at);

CREATE TABLE IF NOT EXISTS budgets (
    id                  INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id             INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id           INTEGER NOT NULL DEFAULT 0,
    category_id         INTEGER NOT NULL DEFAULT 0,
    monthly_limit       REAL NOT NULL CHECK (monthly_limit > 0),
    alert_threshold_pct REAL NOT NULL DEFAULT 80.0,
    note                TEXT NOT NULL DEFAULT '',
    created_at          TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at          TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, category_id)
);

CREATE INDEX IF NOT EXISTS idx_budgets_lookup
    ON budgets(user_id, ledger_id);
