-- V059: 支出侧周期账单、订阅与负债摊还表 (PostgreSQL)

CREATE TABLE IF NOT EXISTS recurring_bills (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id BIGINT NOT NULL DEFAULT 0,
    name VARCHAR(128) NOT NULL,
    bill_type VARCHAR(24) NOT NULL,
    funding_asset_id BIGINT NOT NULL REFERENCES assets(id),
    liability_asset_id BIGINT REFERENCES assets(id),
    category_id BIGINT REFERENCES categories(id),
    tag_ids_json TEXT NOT NULL DEFAULT '[]',
    currency VARCHAR(16) NOT NULL DEFAULT 'CNY',
    amount NUMERIC(18,4) NOT NULL DEFAULT 0,
    remaining_principal NUMERIC(18,4) NOT NULL DEFAULT 0,
    amortization_method VARCHAR(24) NOT NULL DEFAULT 'none',
    annual_rate_pct NUMERIC(10,6) NOT NULL DEFAULT 0,
    total_periods INTEGER NOT NULL DEFAULT 0,
    completed_periods INTEGER NOT NULL DEFAULT 0,
    frequency VARCHAR(24) NOT NULL DEFAULT 'monthly',
    day_of_period INTEGER NOT NULL DEFAULT 1,
    statement_day INTEGER NOT NULL DEFAULT 0,
    start_date VARCHAR(16) NOT NULL,
    end_date VARCHAR(16) NOT NULL DEFAULT '',
    next_due_date VARCHAR(16) NOT NULL,
    lead_days INTEGER NOT NULL DEFAULT 3,
    auto_post BOOLEAN NOT NULL DEFAULT false,
    status VARCHAR(24) NOT NULL DEFAULT 'active',
    idempotency_key VARCHAR(128),
    note TEXT NOT NULL DEFAULT '',
    created_at TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_recurring_bills_due
    ON recurring_bills(status, next_due_date);
CREATE INDEX IF NOT EXISTS idx_recurring_bills_ledger
    ON recurring_bills(user_id, ledger_id, status);
CREATE UNIQUE INDEX IF NOT EXISTS idx_recurring_bills_idem
    ON recurring_bills(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL AND idempotency_key != '';

CREATE TABLE IF NOT EXISTS recurring_bill_occurrences (
    id BIGSERIAL PRIMARY KEY,
    bill_id BIGINT NOT NULL REFERENCES recurring_bills(id) ON DELETE CASCADE,
    user_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id BIGINT NOT NULL DEFAULT 0,
    period_no INTEGER NOT NULL,
    period_date VARCHAR(16) NOT NULL,
    principal_amount NUMERIC(18,4) NOT NULL DEFAULT 0,
    interest_amount NUMERIC(18,4) NOT NULL DEFAULT 0,
    fee_amount NUMERIC(18,4) NOT NULL DEFAULT 0,
    total_amount NUMERIC(18,4) NOT NULL DEFAULT 0,
    actual_amount NUMERIC(18,4) NOT NULL DEFAULT 0,
    status VARCHAR(24) NOT NULL DEFAULT 'pending',
    expense_id BIGINT REFERENCES daily_expenses(id),
    transfer_id BIGINT REFERENCES transfers(id),
    idempotency_key VARCHAR(128) NOT NULL,
    last_error TEXT NOT NULL DEFAULT '',
    executed_at TIMESTAMPTZ,
    created_at TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP
);

CREATE UNIQUE INDEX IF NOT EXISTS idx_recurring_occ_bill_date
    ON recurring_bill_occurrences(bill_id, period_date);
CREATE INDEX IF NOT EXISTS idx_recurring_occ_ledger_status
    ON recurring_bill_occurrences(ledger_id, status, period_date);
CREATE INDEX IF NOT EXISTS idx_recurring_occ_bill_period
    ON recurring_bill_occurrences(bill_id, period_no DESC);
