-- V043: 主动式财务洞察忽略状态与每日高优推送偏好
CREATE TABLE IF NOT EXISTS ai_insight_dismissals (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id      INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id    INTEGER NOT NULL DEFAULT 0,
    fingerprint  TEXT NOT NULL,
    snooze_until TEXT NOT NULL,
    created_at   TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, fingerprint)
);

CREATE INDEX IF NOT EXISTS idx_ai_insight_dismissals_lookup
    ON ai_insight_dismissals(user_id, ledger_id, snooze_until);

CREATE TABLE IF NOT EXISTS ai_insight_push_prefs (
    user_id                INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id              INTEGER NOT NULL DEFAULT 0,
    enabled                INTEGER NOT NULL DEFAULT 0,
    min_severity           TEXT NOT NULL DEFAULT 'warning' CHECK (min_severity IN ('warning', 'critical')),
    last_push_date         TEXT NOT NULL DEFAULT '',
    last_fingerprints_hash TEXT NOT NULL DEFAULT '',
    updated_at             TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY(user_id, ledger_id)
);
