-- V064: Budget enhancement - yearly/custom periods, snapshots, alert preferences

ALTER TABLE budgets ADD COLUMN IF NOT EXISTS period TEXT NOT NULL DEFAULT 'monthly';
ALTER TABLE budgets ADD COLUMN IF NOT EXISTS custom_start TEXT DEFAULT '';
ALTER TABLE budgets ADD COLUMN IF NOT EXISTS custom_end TEXT DEFAULT '';

CREATE TABLE IF NOT EXISTS budget_snapshots (
    id                  SERIAL PRIMARY KEY,
    user_id             INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    budget_id           INTEGER NOT NULL REFERENCES budgets(id) ON DELETE CASCADE,
    snapshot_date       TEXT NOT NULL,
    period_start        TEXT NOT NULL,
    period_end          TEXT NOT NULL,
    total_limit         TEXT NOT NULL,
    total_spent         TEXT NOT NULL,
    spent_pct           REAL NOT NULL DEFAULT 0.0,
    alert_threshold_pct REAL NOT NULL DEFAULT 80.0,
    alert_fired         INTEGER NOT NULL DEFAULT 0,
    alert_fired_at      TEXT,
    UNIQUE(user_id, budget_id, snapshot_date)
);

CREATE TABLE IF NOT EXISTS budget_alert_prefs (
    id              SERIAL PRIMARY KEY,
    user_id         INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id       INTEGER NOT NULL DEFAULT 1,
    realtime_check  INTEGER NOT NULL DEFAULT 1,
    check_interval  INTEGER NOT NULL DEFAULT 3600,
    channels        TEXT NOT NULL DEFAULT 'in_app',
    quiet_start     TEXT DEFAULT '22:00',
    quiet_end       TEXT DEFAULT '08:00',
    updated_at      TEXT NOT NULL DEFAULT TO_CHAR(NOW() AT TIME ZONE 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS"Z"'),
    UNIQUE(user_id, ledger_id)
);
