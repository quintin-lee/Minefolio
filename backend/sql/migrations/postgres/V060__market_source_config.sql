-- V060: Market source preferences and health tracking (PostgreSQL)

CREATE TABLE IF NOT EXISTS market_source_prefs (
    id           SERIAL PRIMARY KEY,
    user_id      INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    source_type  TEXT NOT NULL,
    driver_name  TEXT NOT NULL,
    priority     INTEGER NOT NULL DEFAULT 0,
    enabled      INTEGER NOT NULL DEFAULT 1,
    config_json  TEXT DEFAULT '{}',
    created_at   TEXT NOT NULL DEFAULT TO_CHAR(NOW() AT TIME ZONE 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS"Z"'),
    updated_at   TEXT NOT NULL DEFAULT TO_CHAR(NOW() AT TIME ZONE 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS"Z"'),
    UNIQUE(user_id, source_type, driver_name)
);

CREATE TABLE IF NOT EXISTS market_source_health (
    id              SERIAL PRIMARY KEY,
    driver_name     TEXT NOT NULL,
    stat_date       TEXT NOT NULL,
    total_calls     INTEGER NOT NULL DEFAULT 0,
    success_calls   INTEGER NOT NULL DEFAULT 0,
    avg_latency_ms  INTEGER NOT NULL DEFAULT 0,
    last_error      TEXT DEFAULT '',
    updated_at      TEXT NOT NULL DEFAULT TO_CHAR(NOW() AT TIME ZONE 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS"Z"'),
    UNIQUE(driver_name, stat_date)
);
