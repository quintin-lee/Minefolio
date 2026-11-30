-- V045: 持仓每日盈亏明细与净值估算元数据 (PostgreSQL)
ALTER TABLE asset_price_history ADD COLUMN IF NOT EXISTS prev_price DECIMAL(18,4) NOT NULL DEFAULT 0;
ALTER TABLE asset_price_history ADD COLUMN IF NOT EXISTS is_estimated INTEGER NOT NULL DEFAULT 0;
ALTER TABLE asset_price_history ADD COLUMN IF NOT EXISTS price_source TEXT NOT NULL DEFAULT '';

CREATE TABLE IF NOT EXISTS holding_daily_pnl (
    id                BIGSERIAL PRIMARY KEY,
    user_id           BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id         BIGINT NOT NULL DEFAULT 0,
    asset_id          BIGINT NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
    pnl_date          TEXT NOT NULL,
    quantity          DECIMAL(18,4) NOT NULL DEFAULT 0,
    prev_net_value    DECIMAL(18,4) NOT NULL DEFAULT 0,
    net_value         DECIMAL(18,4) NOT NULL DEFAULT 0,
    prev_market_value DECIMAL(18,2) NOT NULL DEFAULT 0,
    market_value      DECIMAL(18,2) NOT NULL DEFAULT 0,
    daily_pnl         DECIMAL(18,2) NOT NULL DEFAULT 0,
    daily_pnl_pct     DECIMAL(10,4) NOT NULL DEFAULT 0,
    currency          TEXT NOT NULL DEFAULT 'CNY',
    fx_rate_to_cny    DECIMAL(18,6) NOT NULL DEFAULT 1.0,
    daily_pnl_cny     DECIMAL(18,2) NOT NULL DEFAULT 0,
    is_estimated      INTEGER NOT NULL DEFAULT 0,
    updated_at        TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, asset_id, pnl_date)
);

CREATE INDEX IF NOT EXISTS idx_holding_daily_pnl_user_date
    ON holding_daily_pnl(user_id, ledger_id, pnl_date DESC);

CREATE INDEX IF NOT EXISTS idx_holding_daily_pnl_asset_date
    ON holding_daily_pnl(asset_id, pnl_date DESC);
