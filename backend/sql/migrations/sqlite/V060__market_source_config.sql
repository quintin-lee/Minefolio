-- V060: Market source preferences and health tracking
-- Supports user-configurable driver priority and per-driver success/failure statistics

CREATE TABLE IF NOT EXISTS market_source_prefs (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id      INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    source_type  TEXT NOT NULL,
    driver_name  TEXT NOT NULL,
    priority     INTEGER NOT NULL DEFAULT 0,
    enabled      INTEGER NOT NULL DEFAULT 1,
    config_json  TEXT DEFAULT '{}',
    created_at   TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now')),
    updated_at   TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now')),
    UNIQUE(user_id, source_type, driver_name)
);

CREATE TABLE IF NOT EXISTS market_source_health (
    id              INTEGER PRIMARY KEY AUTOINCREMENT,
    driver_name     TEXT NOT NULL,
    stat_date       TEXT NOT NULL,
    total_calls     INTEGER NOT NULL DEFAULT 0,
    success_calls   INTEGER NOT NULL DEFAULT 0,
    avg_latency_ms  INTEGER NOT NULL DEFAULT 0,
    last_error      TEXT DEFAULT '',
    updated_at      TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now')),
    UNIQUE(driver_name, stat_date)
);
