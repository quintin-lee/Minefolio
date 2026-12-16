-- V066: 账本/资产/流水/汇率高频查询复合索引 (PostgreSQL)

CREATE INDEX IF NOT EXISTS idx_assets_ledger_account
    ON assets(ledger_id, account_id);

CREATE INDEX IF NOT EXISTS idx_transactions_asset_date_id
    ON transactions(asset_id, transaction_date, id);

CREATE INDEX IF NOT EXISTS idx_transactions_ledger_date
    ON transactions(ledger_id, transaction_date);

CREATE INDEX IF NOT EXISTS idx_asset_balance_logs_asset_created
    ON asset_balance_logs(asset_id, created_at);

CREATE INDEX IF NOT EXISTS idx_exchange_rate_history_cur_date
    ON exchange_rate_history(base_currency, target_currency, rate_date DESC);

CREATE INDEX IF NOT EXISTS idx_exchange_rates_manual
    ON exchange_rates(manual, base_currency, target_currency);
