-- V070: 转账客户端幂等键 (PostgreSQL)
ALTER TABLE transfers ADD COLUMN IF NOT EXISTS idempotency_key TEXT;
CREATE UNIQUE INDEX IF NOT EXISTS idx_transfers_user_idempotency
    ON transfers(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL;
