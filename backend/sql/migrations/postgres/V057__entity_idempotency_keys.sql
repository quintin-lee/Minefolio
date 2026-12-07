-- V057: 账户/资产/分类/标签客户端幂等键 (PostgreSQL)

ALTER TABLE accounts ADD COLUMN IF NOT EXISTS idempotency_key TEXT;
ALTER TABLE assets ADD COLUMN IF NOT EXISTS idempotency_key TEXT;
ALTER TABLE categories ADD COLUMN IF NOT EXISTS idempotency_key TEXT;
ALTER TABLE tags ADD COLUMN IF NOT EXISTS idempotency_key TEXT;

CREATE UNIQUE INDEX IF NOT EXISTS idx_accounts_user_idempotency
    ON accounts(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL;

CREATE UNIQUE INDEX IF NOT EXISTS idx_assets_user_idempotency
    ON assets(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL;

CREATE UNIQUE INDEX IF NOT EXISTS idx_categories_user_idempotency
    ON categories(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL;

CREATE UNIQUE INDEX IF NOT EXISTS idx_tags_user_idempotency
    ON tags(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL;
