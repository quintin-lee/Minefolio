-- V056: 市场指数历史行情与目标资产配置表 (SQLite)

CREATE TABLE IF NOT EXISTS market_index_history (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    symbol TEXT NOT NULL,
    price_date TEXT NOT NULL,
    close_price REAL NOT NULL,
    prev_close REAL NOT NULL DEFAULT 0,
    currency TEXT NOT NULL DEFAULT 'CNY',
    updated_at DATETIME DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(symbol, price_date)
);

CREATE INDEX IF NOT EXISTS idx_market_index_history_sym_date
    ON market_index_history(symbol, price_date);

CREATE TABLE IF NOT EXISTS target_allocations (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id INTEGER NOT NULL,
    ledger_id INTEGER NOT NULL DEFAULT 0,
    dimension TEXT NOT NULL,
    bucket_key TEXT NOT NULL,
    target_weight REAL NOT NULL,
    created_at DATETIME DEFAULT CURRENT_TIMESTAMP,
    updated_at DATETIME DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, dimension, bucket_key)
);

CREATE INDEX IF NOT EXISTS idx_target_allocations_user_dim
    ON target_allocations(user_id, ledger_id, dimension);
