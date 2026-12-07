-- V059: 支出侧周期账单、订阅与负债摊还表 (SQLite)

CREATE TABLE IF NOT EXISTS recurring_bills (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id INTEGER NOT NULL DEFAULT 0,
    name TEXT NOT NULL,
    bill_type TEXT NOT NULL,
    funding_asset_id INTEGER NOT NULL REFERENCES assets(id),
    liability_asset_id INTEGER REFERENCES assets(id),
    category_id INTEGER REFERENCES categories(id),
    tag_ids_json TEXT NOT NULL DEFAULT '[]',
    currency TEXT NOT NULL DEFAULT 'CNY',
    amount DECIMAL(18,4) NOT NULL DEFAULT 0,
    remaining_principal DECIMAL(18,4) NOT NULL DEFAULT 0,
    amortization_method TEXT NOT NULL DEFAULT 'none',
    annual_rate_pct DECIMAL(10,6) NOT NULL DEFAULT 0,
    total_periods INTEGER NOT NULL DEFAULT 0,
    completed_periods INTEGER NOT NULL DEFAULT 0,
    frequency TEXT NOT NULL DEFAULT 'monthly',
    day_of_period INTEGER NOT NULL DEFAULT 1,
    statement_day INTEGER NOT NULL DEFAULT 0,
    start_date TEXT NOT NULL,
    end_date TEXT NOT NULL DEFAULT '',
    next_due_date TEXT NOT NULL,
    lead_days INTEGER NOT NULL DEFAULT 3,
    auto_post INTEGER NOT NULL DEFAULT 0,
    status TEXT NOT NULL DEFAULT 'active',
    idempotency_key TEXT,
    note TEXT NOT NULL DEFAULT '',
    created_at DATETIME DEFAULT CURRENT_TIMESTAMP,
    updated_at DATETIME DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_recurring_bills_due
    ON recurring_bills(status, next_due_date);
CREATE INDEX IF NOT EXISTS idx_recurring_bills_ledger
    ON recurring_bills(user_id, ledger_id, status);
CREATE UNIQUE INDEX IF NOT EXISTS idx_recurring_bills_idem
    ON recurring_bills(user_id, idempotency_key)
    WHERE idempotency_key IS NOT NULL AND idempotency_key != '';

CREATE TABLE IF NOT EXISTS recurring_bill_occurrences (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    bill_id INTEGER NOT NULL REFERENCES recurring_bills(id) ON DELETE CASCADE,
    user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id INTEGER NOT NULL DEFAULT 0,
    period_no INTEGER NOT NULL,
    period_date TEXT NOT NULL,
    principal_amount DECIMAL(18,4) NOT NULL DEFAULT 0,
    interest_amount DECIMAL(18,4) NOT NULL DEFAULT 0,
    fee_amount DECIMAL(18,4) NOT NULL DEFAULT 0,
    total_amount DECIMAL(18,4) NOT NULL DEFAULT 0,
    actual_amount DECIMAL(18,4) NOT NULL DEFAULT 0,
    status TEXT NOT NULL DEFAULT 'pending',
    expense_id INTEGER REFERENCES daily_expenses(id),
    transfer_id INTEGER REFERENCES transfers(id),
    idempotency_key TEXT NOT NULL,
    last_error TEXT NOT NULL DEFAULT '',
    executed_at TEXT,
    created_at DATETIME DEFAULT CURRENT_TIMESTAMP,
    updated_at DATETIME DEFAULT CURRENT_TIMESTAMP
);

CREATE UNIQUE INDEX IF NOT EXISTS idx_recurring_occ_bill_date
    ON recurring_bill_occurrences(bill_id, period_date);
CREATE INDEX IF NOT EXISTS idx_recurring_occ_ledger_status
    ON recurring_bill_occurrences(ledger_id, status, period_date);
CREATE INDEX IF NOT EXISTS idx_recurring_occ_bill_period
    ON recurring_bill_occurrences(bill_id, period_no DESC);
