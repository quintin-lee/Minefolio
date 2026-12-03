-- V052: 日常收支客户端幂等键 (PostgreSQL)

ALTER TABLE daily_expenses ADD COLUMN IF NOT EXISTS idempotency_key TEXT;

CREATE UNIQUE INDEX IF NOT EXISTS idx_daily_expenses_user_idempotency
    ON daily_expenses(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL;
