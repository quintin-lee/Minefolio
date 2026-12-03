-- V051: 交易客户端幂等键 (PostgreSQL)

ALTER TABLE transactions ADD COLUMN IF NOT EXISTS idempotency_key TEXT;

CREATE UNIQUE INDEX IF NOT EXISTS idx_transactions_user_idempotency
    ON transactions(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL;
