-- Minefolio PostgreSQL 数据库初始化脚本

CREATE TABLE IF NOT EXISTS users (
    id                BIGSERIAL PRIMARY KEY,
    username          TEXT UNIQUE NOT NULL,
    password          TEXT NOT NULL,
    token_version     BIGINT NOT NULL DEFAULT 0,
    totp_secret       TEXT DEFAULT '',
    totp_enabled      BOOLEAN DEFAULT FALSE,
    totp_backup_codes TEXT DEFAULT '',
    oauth_provider    TEXT DEFAULT '',
    oauth_id          TEXT DEFAULT '',
    role              VARCHAR(32) NOT NULL DEFAULT 'user' CHECK(role IN ('admin', 'user')),
    disabled          INTEGER NOT NULL DEFAULT 0,
    created_at        TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

-- 账本空间主表（置于 transfers / category_seed_state 之前以满足外键依赖）
CREATE TABLE IF NOT EXISTS ledgers (
    id BIGSERIAL PRIMARY KEY,
    owner_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    name VARCHAR(128) NOT NULL,
    description TEXT DEFAULT '',
    currency VARCHAR(16) NOT NULL DEFAULT 'CNY',
    icon VARCHAR(64) DEFAULT 'ph:wallet',
    color VARCHAR(32) DEFAULT '#3b82f6',
    is_default INTEGER NOT NULL DEFAULT 0,
    invite_code VARCHAR(32) UNIQUE,
    invite_expires_at TIMESTAMP,
    created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_ledgers_owner ON ledgers(owner_id);
CREATE INDEX IF NOT EXISTS idx_ledgers_invite ON ledgers(invite_code);

-- 账本成员关系表
CREATE TABLE IF NOT EXISTS ledger_members (
    id BIGSERIAL PRIMARY KEY,
    ledger_id BIGINT NOT NULL REFERENCES ledgers(id) ON DELETE CASCADE,
    user_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    role VARCHAR(32) NOT NULL CHECK (role IN ('owner', 'editor', 'viewer')),
    joined_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE (ledger_id, user_id)
);
CREATE INDEX IF NOT EXISTS idx_ledger_members_user ON ledger_members(user_id);
CREATE INDEX IF NOT EXISTS idx_ledger_members_ledger ON ledger_members(ledger_id);

CREATE TABLE IF NOT EXISTS categories (
    id         BIGSERIAL PRIMARY KEY,
    user_id    BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    name       TEXT NOT NULL,
    parent_id  BIGINT REFERENCES categories(id) ON DELETE SET NULL,
    type       TEXT NOT NULL DEFAULT 'asset' CHECK(type IN ('asset','income','expense','transaction')),
    asset_type TEXT DEFAULT 'cash' CHECK(asset_type IN (
        'cash','stock','fund','bond','crypto',
        'real_estate','vehicle','other_asset',
        'loan','credit_card','other_liability'
    )),
    currency   TEXT DEFAULT 'CNY',
    icon       TEXT,
    sort_order INTEGER DEFAULT 0,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    idempotency_key TEXT,
    UNIQUE(user_id, name, parent_id)
);

CREATE TABLE IF NOT EXISTS assets (
    id            BIGSERIAL PRIMARY KEY,
    token_version BIGINT NOT NULL DEFAULT 0,
    user_id       BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    category_id   BIGINT NOT NULL REFERENCES categories(id) ON DELETE RESTRICT,
    name          TEXT NOT NULL,
    account_no    TEXT,
    symbol        TEXT DEFAULT '',
    quote_source  TEXT DEFAULT '',
    last_sync_at  TIMESTAMP,
    current_value DECIMAL(18,2) DEFAULT 0,
    quantity      NUMERIC(28,8) NOT NULL DEFAULT 0,
    cost_basis    NUMERIC(28,8) NOT NULL DEFAULT 0,
    net_value     NUMERIC(28,8) NOT NULL DEFAULT 0,
    currency      TEXT DEFAULT 'CNY',
    note          TEXT,
    created_at    TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at    TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    idempotency_key TEXT
);

CREATE TABLE IF NOT EXISTS asset_price_history (
    id           BIGSERIAL PRIMARY KEY,
    asset_id     BIGINT NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
    price_date   DATE NOT NULL,
    price        NUMERIC(28,8) NOT NULL,
    currency     VARCHAR(16) DEFAULT 'CNY',
    prev_price   NUMERIC(28,8) NOT NULL DEFAULT 0,
    is_estimated INTEGER NOT NULL DEFAULT 0,
    price_source TEXT NOT NULL DEFAULT '',
    created_at   TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(asset_id, price_date)
);

CREATE INDEX IF NOT EXISTS idx_price_history_asset_date 
    ON asset_price_history(asset_id, price_date DESC);

CREATE TABLE IF NOT EXISTS transactions (
    id               BIGSERIAL PRIMARY KEY,
    user_id          BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    asset_id         BIGINT NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
    linked_asset_id  BIGINT REFERENCES assets(id) ON DELETE SET NULL,
    category_id      BIGINT REFERENCES categories(id) ON DELETE RESTRICT,
    source_type      TEXT NOT NULL DEFAULT 'expense' CHECK(source_type IN ('income', 'expense')),
    transaction_type TEXT NOT NULL,
    direction        TEXT NOT NULL DEFAULT 'out' CHECK(direction IN ('in','out','neutral')),
    linked_direction TEXT CHECK(linked_direction IN ('in','out','neutral')),
    amount           DECIMAL(18,2) NOT NULL,
    price_per_unit   NUMERIC(28,8),
    quantity         NUMERIC(28,8),
    fee              DECIMAL(18,2) DEFAULT 0,
    parent_tx_id     BIGINT REFERENCES transactions(id) ON DELETE CASCADE,
    currency         TEXT DEFAULT 'CNY',
    transaction_date TIMESTAMP NOT NULL,
    note             TEXT,
    is_opening       INTEGER NOT NULL DEFAULT 0,
    idempotency_key  TEXT,
    created_at       TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS transfers (
    id            BIGSERIAL PRIMARY KEY,
    token_version BIGINT NOT NULL DEFAULT 0,
    user_id       BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    from_asset_id BIGINT NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
    to_asset_id   BIGINT NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
    amount        DECIMAL(18,2) NOT NULL,
    currency      TEXT DEFAULT 'CNY',
    transfer_date TIMESTAMP NOT NULL,
    note          TEXT,
    ledger_id     BIGINT REFERENCES ledgers(id) ON DELETE SET NULL,
    from_tx_id    BIGINT REFERENCES transactions(id) ON DELETE CASCADE,
    to_tx_id      BIGINT REFERENCES transactions(id) ON DELETE CASCADE,
    idempotency_key TEXT,
    created_at    TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_transfers_user ON transfers(user_id);
CREATE INDEX IF NOT EXISTS idx_transfers_ledger ON transfers(ledger_id);
CREATE INDEX IF NOT EXISTS idx_transfers_from_asset ON transfers(from_asset_id);
CREATE INDEX IF NOT EXISTS idx_transfers_to_asset ON transfers(to_asset_id);
CREATE INDEX IF NOT EXISTS idx_transfers_from_tx ON transfers(from_tx_id);
CREATE INDEX IF NOT EXISTS idx_transfers_to_tx ON transfers(to_tx_id);
CREATE UNIQUE INDEX IF NOT EXISTS idx_transfers_user_idempotency ON transfers(user_id, idempotency_key) WHERE idempotency_key IS NOT NULL;

CREATE TABLE IF NOT EXISTS tags (
    id         BIGSERIAL PRIMARY KEY,
    user_id    BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    name       TEXT NOT NULL,
    color      TEXT DEFAULT '',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    idempotency_key TEXT,
    UNIQUE(user_id, name)
);

CREATE TABLE IF NOT EXISTS daily_expenses (
    id           BIGSERIAL PRIMARY KEY,
    user_id      BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    category_id  BIGINT NOT NULL REFERENCES categories(id) ON DELETE RESTRICT,
    asset_id     BIGINT NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
    expense_type TEXT NOT NULL CHECK(expense_type IN ('expense', 'income')),
    amount       DECIMAL(18,2) NOT NULL,
    currency     TEXT DEFAULT 'CNY',
    expense_date TIMESTAMP NOT NULL,
    note         TEXT,
    created_at   TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at   TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    idempotency_key TEXT
);

CREATE TABLE IF NOT EXISTS expense_tags (
    expense_id BIGINT NOT NULL REFERENCES daily_expenses(id) ON DELETE CASCADE,
    tag_id     BIGINT NOT NULL REFERENCES tags(id) ON DELETE CASCADE,
    PRIMARY KEY (expense_id, tag_id)
);

CREATE INDEX IF NOT EXISTS idx_daily_expenses_date ON daily_expenses(expense_date);
CREATE INDEX IF NOT EXISTS idx_daily_expenses_type ON daily_expenses(expense_type);
CREATE INDEX IF NOT EXISTS idx_daily_expenses_cat ON daily_expenses(category_id);
CREATE INDEX IF NOT EXISTS idx_tags_user ON tags(user_id);
CREATE INDEX IF NOT EXISTS idx_expense_tags_tag ON expense_tags(tag_id);

-- 资产余额审计日志（只增不删；asset_id 不设外键——删资产后日志保留）
CREATE TABLE IF NOT EXISTS asset_balance_logs (
    id            BIGSERIAL PRIMARY KEY,
    token_version BIGINT NOT NULL DEFAULT 0,
    asset_id      BIGINT NOT NULL,
    user_id       BIGINT NOT NULL REFERENCES users(id),
    delta         DECIMAL(18,2) NOT NULL,
    balance_after DECIMAL(18,2) NOT NULL,
    source_type   TEXT NOT NULL,
    source_id     BIGINT NOT NULL,
    note          TEXT,
    created_at    TIMESTAMP NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_balance_logs_asset ON asset_balance_logs(asset_id, created_at);
CREATE INDEX IF NOT EXISTS idx_categories_user_parent ON categories(user_id, parent_id);
CREATE INDEX IF NOT EXISTS idx_categories_user_type ON categories(user_id, type);

-- 默认分类种子状态（按用户与账本级追踪；V008）
CREATE TABLE IF NOT EXISTS category_seed_state (
    user_id    BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id  BIGINT NOT NULL REFERENCES ledgers(id) ON DELETE CASCADE,
    seeded_at  TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY (user_id, ledger_id)
);

-- 默认标签种子状态（按用户追踪；V041 建表 / V042 版本化，幂等懒种子）
CREATE TABLE IF NOT EXISTS tag_seed_state (
    user_id       BIGINT PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
    seeded_at     TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    seed_version  INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE IF NOT EXISTS ai_sessions (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL REFERENCES users(id),
    title TEXT NOT NULL DEFAULT '新对话',
    model TEXT NOT NULL DEFAULT 'deepseek-chat',
    provider TEXT NOT NULL DEFAULT 'deepseek',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS ai_messages (
    id BIGSERIAL PRIMARY KEY,
    session_id BIGINT NOT NULL REFERENCES ai_sessions(id) ON DELETE CASCADE,
    role TEXT NOT NULL CHECK(role IN ('user', 'assistant')),
    content TEXT NOT NULL,
    thinking_content TEXT DEFAULT '',
    tool_calls TEXT DEFAULT '',
    memory_refs TEXT NOT NULL DEFAULT '',
    model TEXT,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_ai_messages_session ON ai_messages(session_id, created_at);

CREATE TABLE IF NOT EXISTS ai_traces (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL REFERENCES users(id),
    session_id BIGINT REFERENCES ai_sessions(id) ON DELETE CASCADE,
    provider TEXT NOT NULL DEFAULT '',
    model TEXT NOT NULL DEFAULT '',
    input_messages TEXT NOT NULL DEFAULT '[]',
    output_content TEXT NOT NULL DEFAULT '',
    system_prompt TEXT NOT NULL DEFAULT '',
    prompt_tokens INTEGER DEFAULT 0,
    completion_tokens INTEGER DEFAULT 0,
    total_tokens INTEGER DEFAULT 0,
    latency_ms INTEGER DEFAULT 0,
    first_token_ms INTEGER DEFAULT 0,
    tokens_per_sec DOUBLE PRECISION DEFAULT 0,
    cost_usd DOUBLE PRECISION DEFAULT 0,
    temperature DOUBLE PRECISION DEFAULT 0,
    max_tokens INTEGER DEFAULT 0,
    top_p DOUBLE PRECISION DEFAULT 0,
    status TEXT NOT NULL DEFAULT 'ok',
    error_message TEXT NOT NULL DEFAULT '',
    metadata TEXT NOT NULL DEFAULT '{}',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_ai_traces_session ON ai_traces(session_id);
CREATE INDEX IF NOT EXISTS idx_ai_traces_user ON ai_traces(user_id, created_at);
CREATE INDEX IF NOT EXISTS idx_ai_traces_provider ON ai_traces(user_id, provider);
CREATE INDEX IF NOT EXISTS idx_ai_traces_model ON ai_traces(user_id, model);

CREATE TABLE IF NOT EXISTS ai_settings (
    id INTEGER PRIMARY KEY CHECK(id = 1),
    config_json TEXT NOT NULL DEFAULT '{}',
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

-- AI 会话摘要持久化 (V010)
CREATE TABLE IF NOT EXISTS ai_session_summaries (
    id BIGSERIAL PRIMARY KEY,
    session_id BIGINT NOT NULL UNIQUE REFERENCES ai_sessions(id) ON DELETE CASCADE,
    user_id BIGINT NOT NULL REFERENCES users(id),
    summary_text TEXT NOT NULL DEFAULT '',
    token_count INTEGER NOT NULL DEFAULT 0,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_ai_session_summaries_user ON ai_session_summaries(user_id, updated_at);

-- 储蓄目标表 (V009)
CREATE TABLE IF NOT EXISTS savings_goals (
    id             BIGSERIAL PRIMARY KEY,
    user_id        BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    name           TEXT NOT NULL,
    target_amount  NUMERIC(20,4) NOT NULL,
    current_amount NUMERIC(20,4) NOT NULL DEFAULT 0,
    deadline       TEXT,
    note           TEXT,
    created_at     TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_savings_goals_user ON savings_goals(user_id);

-- MCP 服务器与工具 schema 缓存 (V011)
CREATE TABLE IF NOT EXISTS mcp_server (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    name VARCHAR(128) NOT NULL,
    transport VARCHAR(16) NOT NULL CHECK (transport IN ('http','stdio')),
    url VARCHAR(512),
    command VARCHAR(512),
    args JSONB,
    env JSONB,
    headers JSONB,
    secret_ref VARCHAR(128),
    enabled BOOLEAN NOT NULL DEFAULT true,
    timeout_ms INTEGER NOT NULL DEFAULT 30000,
    discovered_at TIMESTAMPTZ,
    created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    UNIQUE (user_id, name)
);

CREATE TABLE IF NOT EXISTS mcp_server_tool (
    id BIGSERIAL PRIMARY KEY,
    server_id BIGINT NOT NULL REFERENCES mcp_server(id) ON DELETE CASCADE,
    user_id BIGINT NOT NULL,
    tool_name VARCHAR(128) NOT NULL,
    qualified_name VARCHAR(192) NOT NULL,
    description TEXT,
    input_schema JSONB NOT NULL,
    is_mutation BOOLEAN NOT NULL DEFAULT false,
    risk_level VARCHAR(16) NOT NULL DEFAULT 'medium' CHECK (risk_level IN ('low','medium','high')),
    fetched_at TIMESTAMPTZ NOT NULL,
    UNIQUE (user_id, qualified_name)
);

CREATE INDEX IF NOT EXISTS idx_mcp_server_user ON mcp_server(user_id, enabled);
CREATE INDEX IF NOT EXISTS idx_mcp_server_tool_user ON mcp_server_tool(user_id);

-- 定投计划表
CREATE TABLE IF NOT EXISTS dca_plans (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL REFERENCES users(id),
    target_asset_id BIGINT NOT NULL REFERENCES assets(id),
    funding_asset_id BIGINT NOT NULL REFERENCES assets(id),
    ledger_id BIGINT,
    name VARCHAR(128) NOT NULL,
    frequency VARCHAR(32) NOT NULL DEFAULT 'monthly', -- 'weekly', 'biweekly', 'monthly'
    day_of_period INT NOT NULL DEFAULT 1,            -- 周几(1-7) 或 每月几号(1-31)
    amount NUMERIC(20,4) NOT NULL,
    target_profit_rate NUMERIC(18,6) DEFAULT 0,       -- 目标止盈率(如 0.15 表示 15%)
    target_total_amount NUMERIC(20,4) DEFAULT 0,
    target_total_periods INT DEFAULT 0,
    status VARCHAR(32) NOT NULL DEFAULT 'active',     -- 'active', 'paused', 'completed'
    note TEXT DEFAULT '',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_dca_plans_user_status ON dca_plans(user_id, status);
CREATE INDEX IF NOT EXISTS idx_dca_plans_ledger ON dca_plans(ledger_id);

-- 定投执行记录与待办
CREATE TABLE IF NOT EXISTS dca_executions (
    id BIGSERIAL PRIMARY KEY,
    plan_id BIGINT NOT NULL REFERENCES dca_plans(id) ON DELETE CASCADE,
    user_id BIGINT NOT NULL REFERENCES users(id),
    period_date VARCHAR(16) NOT NULL,                -- YYYY-MM-DD
    planned_amount NUMERIC(20,4) NOT NULL,
    actual_amount NUMERIC(20,4) DEFAULT 0,
    executed_price NUMERIC(28,8) DEFAULT 0,
    executed_quantity NUMERIC(28,8) DEFAULT 0,
    transaction_id BIGINT DEFAULT NULL REFERENCES transactions(id),
    status VARCHAR(32) NOT NULL DEFAULT 'pending',   -- 'pending', 'confirmed', 'skipped'
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE UNIQUE INDEX IF NOT EXISTS idx_dca_exec_plan_period ON dca_executions(plan_id, period_date);
CREATE INDEX IF NOT EXISTS idx_dca_exec_user_pending ON dca_executions(user_id, status);

-- 周期性被动现金流计划表
CREATE TABLE IF NOT EXISTS cashflow_schedules (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL REFERENCES users(id),
    source_asset_id BIGINT NOT NULL REFERENCES assets(id),
    target_asset_id BIGINT NOT NULL REFERENCES assets(id),
    ledger_id BIGINT,
    name VARCHAR(128) NOT NULL,
    flow_type VARCHAR(32) NOT NULL DEFAULT 'dividend', -- 'dividend', 'interest', 'rent', 'maturity'
    frequency VARCHAR(32) NOT NULL DEFAULT 'monthly',  -- 'once', 'monthly', 'quarterly', 'semi_annual', 'annual'
    start_date VARCHAR(16) NOT NULL,                 -- YYYY-MM-DD
    end_date VARCHAR(16) DEFAULT '',                 -- YYYY-MM-DD (可选)
    expected_amount NUMERIC(20,4) NOT NULL,
    status VARCHAR(32) NOT NULL DEFAULT 'active',    -- 'active', 'completed', 'cancelled'
    note TEXT DEFAULT '',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_cashflow_schedules_user ON cashflow_schedules(user_id, status);
CREATE INDEX IF NOT EXISTS idx_cashflow_schedules_ledger ON cashflow_schedules(ledger_id);

-- 业务表 ledger_id 关联
ALTER TABLE assets ADD COLUMN IF NOT EXISTS ledger_id BIGINT;
ALTER TABLE transactions ADD COLUMN IF NOT EXISTS ledger_id BIGINT;
ALTER TABLE daily_expenses ADD COLUMN IF NOT EXISTS ledger_id BIGINT;
ALTER TABLE categories ADD COLUMN IF NOT EXISTS ledger_id BIGINT;

CREATE INDEX IF NOT EXISTS idx_assets_ledger ON assets(ledger_id);
CREATE INDEX IF NOT EXISTS idx_transactions_ledger ON transactions(ledger_id);
CREATE INDEX IF NOT EXISTS idx_daily_expenses_ledger ON daily_expenses(ledger_id);
CREATE INDEX IF NOT EXISTS idx_categories_ledger ON categories(ledger_id);

-- 账户维度（纯容器：账户不记余额；小计 = 子资产 SUM(current_value)）
CREATE TABLE IF NOT EXISTS accounts (
    id           BIGSERIAL PRIMARY KEY,
    user_id      BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id    BIGINT NOT NULL REFERENCES ledgers(id) ON DELETE CASCADE,
    name         TEXT NOT NULL,
    institution  VARCHAR(32) NOT NULL DEFAULT 'other'
                 CHECK (institution IN ('bank_card','platform','broker','fund_platform','cash_wallet','other')),
    account_no   TEXT,
    currency     VARCHAR(16) DEFAULT 'CNY',
    icon         VARCHAR(64),
    note         TEXT,
    sort_order   INTEGER NOT NULL DEFAULT 0,
    archived     BOOLEAN NOT NULL DEFAULT false,
    created_at   TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at   TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    idempotency_key TEXT,
    UNIQUE (user_id, ledger_id, name)
);
CREATE INDEX IF NOT EXISTS idx_accounts_user ON accounts(user_id);
CREATE INDEX IF NOT EXISTS idx_accounts_ledger ON accounts(ledger_id);

ALTER TABLE assets ADD COLUMN IF NOT EXISTS account_id BIGINT REFERENCES accounts(id) ON DELETE RESTRICT;
CREATE INDEX IF NOT EXISTS idx_assets_account ON assets(account_id);

-- 账单导入智能规则表
CREATE TABLE IF NOT EXISTS import_rules (
    id               BIGSERIAL PRIMARY KEY,
    user_id          BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    keyword          TEXT NOT NULL,
    match_field      VARCHAR(32) NOT NULL DEFAULT 'all' CHECK(match_field IN ('all','description','counterparty','note')),
    match_type       VARCHAR(32) NOT NULL DEFAULT 'contains' CHECK(match_type IN ('contains','exact','regex')),
    category_id      BIGINT REFERENCES categories(id) ON DELETE SET NULL,
    target_type      VARCHAR(32) NOT NULL DEFAULT 'expense' CHECK(target_type IN ('expense','income','transaction')),
    priority         INTEGER NOT NULL DEFAULT 100,
    is_active        BOOLEAN NOT NULL DEFAULT TRUE,
    created_at       TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_import_rules_user ON import_rules(user_id, priority ASC);

-- 汇率与多币种折算表
CREATE TABLE IF NOT EXISTS exchange_rates (
    id               BIGSERIAL PRIMARY KEY,
    base_currency    VARCHAR(10) NOT NULL,
    target_currency  VARCHAR(10) NOT NULL,
    rate             NUMERIC(18,6) NOT NULL,
    updated_at       TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    manual           INTEGER NOT NULL DEFAULT 0,
    CONSTRAINT uq_exchange_rates UNIQUE (base_currency, target_currency)
);
CREATE INDEX IF NOT EXISTS idx_exchange_rates_pair ON exchange_rates(base_currency, target_currency);

-- 汇率历史走势快照表
CREATE TABLE IF NOT EXISTS exchange_rate_history (
    id               BIGSERIAL PRIMARY KEY,
    rate_date        VARCHAR(10) NOT NULL,
    base_currency    VARCHAR(10) NOT NULL DEFAULT 'CNY',
    target_currency  VARCHAR(10) NOT NULL,
    rate             NUMERIC(18,6) NOT NULL,
    created_at       TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    CONSTRAINT uq_fx_history UNIQUE (rate_date, base_currency, target_currency)
);
CREATE INDEX IF NOT EXISTS idx_fx_history_date ON exchange_rate_history(rate_date, target_currency);

-- 全球大盘指数持久化表
CREATE TABLE IF NOT EXISTS market_indices (
    symbol          VARCHAR(32) PRIMARY KEY,
    name            VARCHAR(64) NOT NULL,
    category        VARCHAR(32) NOT NULL,
    region_flag     VARCHAR(16) NOT NULL,
    current_price   NUMERIC(20,4) NOT NULL DEFAULT 0,
    change_amount   NUMERIC(20,4) NOT NULL DEFAULT 0,
    change_percent  NUMERIC(20,4) NOT NULL DEFAULT 0,
    prev_close      NUMERIC(20,4) NOT NULL DEFAULT 0,
    open_price      NUMERIC(20,4) NOT NULL DEFAULT 0,
    high_price      NUMERIC(20,4) NOT NULL DEFAULT 0,
    low_price       NUMERIC(20,4) NOT NULL DEFAULT 0,
    currency        VARCHAR(16) NOT NULL DEFAULT 'CNY',
    quote_time      VARCHAR(32) NOT NULL DEFAULT '',
    sparkline       TEXT NOT NULL DEFAULT '[]',
    updated_at      TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_market_indices_cat ON market_indices(category);

INSERT INTO market_indices (symbol, name, category, region_flag, current_price, change_amount, change_percent, prev_close, open_price, high_price, low_price, currency, quote_time, sparkline) VALUES
('sh000001', '上证指数', 'cn', '🇨🇳', 3285.40, 25.40, 0.78, 3260.00, 3270.00, 3295.00, 3265.00, 'CNY', '2026-10-16 15:00:00', '[3265,3270,3275,3280,3278,3282,3284,3285.4]'),
('sz399001', '深证成指', 'cn', '🇨🇳', 10550.20, 54.50, 0.52, 10495.70, 10510.00, 10580.00, 10500.00, 'CNY', '2026-10-16 15:00:00', '[10500,10510,10520,10540,10530,10545,10548,10550.2]'),
('sz399006', '创业板指', 'cn', '🇨🇳', 2188.60, 24.80, 1.15, 2163.80, 2170.00, 2195.00, 2168.00, 'CNY', '2026-10-16 15:00:00', '[2168,2170,2175,2180,2178,2184,2186,2188.6]'),
('sh000300', '沪深300', 'cn', '🇨🇳', 3920.10, 25.20, 0.65, 3894.90, 3905.00, 3930.00, 3900.00, 'CNY', '2026-10-16 15:00:00', '[3900,3905,3910,3915,3912,3918,3919,3920.1]'),
('hkHSI', '恒生指数', 'hk', '🇭🇰', 20630.00, -51.80, -0.25, 20681.80, 20650.00, 20720.00, 20600.00, 'HKD', '2026-10-16 16:00:00', '[20680,20670,20650,20640,20620,20630,20635,20630]'),
('hkHSTECH', '恒生科技', 'hk', '🇭🇰', 4520.50, 18.90, 0.42, 4501.60, 4510.00, 4535.00, 4495.00, 'HKD', '2026-10-16 16:00:00', '[4500,4510,4515,4520,4512,4518,4522,4520.5]'),
('^GSPC', '标普 500', 'us', '🇺🇸', 5864.67, 24.50, 0.42, 5840.17, 5845.00, 5875.00, 5835.00, 'USD', '2026-10-16 16:00:00', '[5840,5845,5850,5855,5860,5862,5863,5864.67]'),
('^IXIC', '纳斯达克', 'us', '🇺🇸', 18373.61, -33.10, -0.18, 18406.71, 18390.00, 18420.00, 18350.00, 'USD', '2026-10-16 16:00:00', '[18400,18390,18385,18370,18365,18370,18372,18373.61]'),
('^DJI', '道琼斯', 'us', '🇺🇸', 43065.22, 150.20, 0.35, 42915.02, 42950.00, 43120.00, 42920.00, 'USD', '2026-10-16 16:00:00', '[42920,42950,42980,43010,43030,43050,43060,43065.22]'),
('^N225', '日经 225', 'global', '🇯🇵', 39180.30, 341.20, 0.88, 38839.10, 38900.00, 39250.00, 38880.00, 'JPY', '2026-10-16 15:00:00', '[38850,38900,38980,39050,39120,39150,39170,39180.3]'),
('^GDAXI', '德国 DAX', 'global', '🇩🇪', 19580.40, 41.10, 0.21, 19539.30, 19550.00, 19610.00, 19530.00, 'EUR', '2026-10-16 17:30:00', '[19540,19550,19560,19570,19565,19575,19578,19580.4]'),
('^FTSE', '英国富时', 'global', '🇬🇧', 8240.10, -4.10, -0.05, 8244.20, 8250.00, 8265.00, 8230.00, 'GBP', '2026-10-16 16:30:00', '[8245,8250,8248,8242,8238,8240,8239,8240.1]'),
('BTC-USD', '比特币', 'crypto', '🪙', 67800.00, 1620.00, 2.45, 66180.00, 66200.00, 68200.00, 66100.00, 'USD', '2026-10-16 15:30:00', '[66200,66500,66800,67100,67400,67600,67750,67800]'),
('ETH-USD', '以太坊', 'crypto', '🪙', 2640.00, 47.20, 1.82, 2592.80, 2600.00, 2660.00, 2590.00, 'USD', '2026-10-16 15:30:00', '[2595,2605,2615,2625,2630,2635,2638,2640]'),
('GC=F', '黄金现货', 'crypto', '🪙', 2680.50, 10.10, 0.38, 2670.40, 2672.00, 2688.00, 2670.00, 'USD', '2026-10-16 15:30:00', '[2671,2673,2675,2678,2676,2679,2680,2680.5]')
ON CONFLICT (symbol) DO NOTHING;

CREATE TABLE IF NOT EXISTS ai_consumed_nonces (
    nonce       VARCHAR(64) PRIMARY KEY,
    expiration  BIGINT NOT NULL,
    user_id     BIGINT NOT NULL,
    consumed_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS idx_ai_consumed_nonces_exp ON ai_consumed_nonces(expiration);

-- 账本检查点快照与交易生效汇率 (V020)
CREATE TABLE IF NOT EXISTS ledger_snapshots (
    id                  BIGSERIAL PRIMARY KEY,
    user_id             BIGINT NOT NULL,
    asset_id            BIGINT NOT NULL,
    snapshot_date       VARCHAR(32) NOT NULL,
    quantity            VARCHAR(64) NOT NULL,
    cost_basis          VARCHAR(64) NOT NULL,
    net_value           VARCHAR(64) NOT NULL,
    current_value       VARCHAR(64) NOT NULL,
    realized_pnl        VARCHAR(64) NOT NULL,
    balance             VARCHAR(64) NOT NULL,
    tx_checkpoint_date  VARCHAR(32) NOT NULL,
    tx_checkpoint_id    BIGINT NOT NULL,
    lots_snapshot_json  TEXT,
    created_at          TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, asset_id, snapshot_date)
);

CREATE INDEX IF NOT EXISTS idx_snapshots_lookup 
    ON ledger_snapshots(user_id, asset_id, snapshot_date DESC);

ALTER TABLE transactions ADD COLUMN IF NOT EXISTS fx_rate_to_cny NUMERIC(18,6) DEFAULT 1.0;

UPDATE transactions SET fx_rate_to_cny = 1.0 
WHERE asset_id IN (SELECT id FROM assets WHERE currency = 'CNY');

-- 资产多策略成本结转与交易批次明细表 (V021)
ALTER TABLE assets ADD COLUMN IF NOT EXISTS cost_method VARCHAR(32) DEFAULT 'weighted_average';

CREATE TABLE IF NOT EXISTS transaction_lots (
    id                  BIGSERIAL PRIMARY KEY,
    user_id             BIGINT NOT NULL,
    asset_id            BIGINT NOT NULL,
    buy_tx_id           BIGINT NOT NULL,
    buy_date            VARCHAR(32) NOT NULL,
    original_quantity   VARCHAR(64) NOT NULL,
    remaining_quantity  VARCHAR(64) NOT NULL,
    cost_per_unit       VARCHAR(64) NOT NULL,
    fee_allocated       VARCHAR(64) NOT NULL,
    status              VARCHAR(16) DEFAULT 'open',
    created_at          TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    FOREIGN KEY(buy_tx_id) REFERENCES transactions(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_lots_open 
    ON transaction_lots(user_id, asset_id, status, buy_date ASC, id ASC);

-- AI Agent Skills (V022)
CREATE TABLE IF NOT EXISTS ai_skills (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    name VARCHAR(64) NOT NULL,
    description VARCHAR(1024) NOT NULL,
    license VARCHAR(64),
    compatibility VARCHAR(500),
    category VARCHAR(64) NOT NULL DEFAULT 'finance',
    tags TEXT,
    enabled SMALLINT NOT NULL DEFAULT 1,
    instructions_l2 TEXT NOT NULL,
    backend VARCHAR(32) NOT NULL DEFAULT 'local' CHECK (backend IN ('local', 'remote')),
    exec_root TEXT,
    exec_path TEXT,
    exec_args TEXT,
    exec_env TEXT,
    timeout_ms INTEGER NOT NULL DEFAULT 30000,
    max_output_bytes INTEGER NOT NULL DEFAULT 65536,
    is_builtin SMALLINT NOT NULL DEFAULT 0,
    created_at TIMESTAMP WITH TIME ZONE NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP WITH TIME ZONE NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE (user_id, name)
);

CREATE INDEX IF NOT EXISTS idx_ai_skills_user_enabled ON ai_skills(user_id, enabled);
CREATE INDEX IF NOT EXISTS idx_ai_skills_category ON ai_skills(user_id, category);

-- Reporting & FX Query Indices (V023)
CREATE INDEX IF NOT EXISTS idx_fx_history_currency_date ON exchange_rate_history(target_currency, rate_date DESC);
CREATE INDEX IF NOT EXISTS idx_transactions_asset_date ON transactions(asset_id, transaction_date);
CREATE UNIQUE INDEX IF NOT EXISTS idx_transactions_user_idempotency ON transactions(user_id, idempotency_key) WHERE idempotency_key IS NOT NULL;
CREATE INDEX IF NOT EXISTS idx_balance_logs_user_date ON asset_balance_logs(user_id, created_at);
CREATE INDEX IF NOT EXISTS idx_daily_expenses_user_date ON daily_expenses(user_id, expense_date);
CREATE UNIQUE INDEX IF NOT EXISTS idx_daily_expenses_user_idempotency ON daily_expenses(user_id, idempotency_key) WHERE idempotency_key IS NOT NULL;
CREATE UNIQUE INDEX IF NOT EXISTS idx_accounts_user_idempotency ON accounts(user_id, idempotency_key) WHERE idempotency_key IS NOT NULL;
CREATE UNIQUE INDEX IF NOT EXISTS idx_assets_user_idempotency ON assets(user_id, idempotency_key) WHERE idempotency_key IS NOT NULL;
CREATE UNIQUE INDEX IF NOT EXISTS idx_categories_user_idempotency ON categories(user_id, idempotency_key) WHERE idempotency_key IS NOT NULL;
CREATE UNIQUE INDEX IF NOT EXISTS idx_tags_user_idempotency ON tags(user_id, idempotency_key) WHERE idempotency_key IS NOT NULL;

-- AI 每日金融资讯与持仓隔离 (V024, V028)
CREATE TABLE IF NOT EXISTS market_news_digests (
    id              BIGSERIAL PRIMARY KEY,
    digest_date     TEXT NOT NULL UNIQUE,
    title           TEXT NOT NULL DEFAULT '',
    macro_summary   TEXT NOT NULL DEFAULT '',
    sector_impacts  TEXT NOT NULL DEFAULT '[]',
    sources         TEXT NOT NULL DEFAULT '[]',
    model_used      TEXT NOT NULL DEFAULT '',
    token_cost      DOUBLE PRECISION NOT NULL DEFAULT 0.0,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_news_digests_date ON market_news_digests(digest_date DESC);

CREATE TABLE IF NOT EXISTS ai_news_reports (
    id                BIGSERIAL PRIMARY KEY,
    user_id           BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id         BIGINT NOT NULL DEFAULT 0,
    report_date       TEXT NOT NULL,
    digest_id         BIGINT NOT NULL DEFAULT 0,
    title             TEXT NOT NULL DEFAULT '',
    summary           TEXT NOT NULL DEFAULT '',
    analysis          TEXT NOT NULL DEFAULT '',
    holdings_snapshot TEXT NOT NULL DEFAULT '[]',
    affected_assets   TEXT NOT NULL DEFAULT '[]',
    sources           TEXT NOT NULL DEFAULT '[]',
    model_used        TEXT NOT NULL DEFAULT '',
    token_cost        DOUBLE PRECISION NOT NULL DEFAULT 0.0,
    status            TEXT NOT NULL DEFAULT 'pending',
    error_msg         TEXT NOT NULL DEFAULT '',
    created_at        TIMESTAMPTZ NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, report_date)
);

CREATE INDEX IF NOT EXISTS idx_news_reports_user_ledger ON ai_news_reports(user_id, ledger_id, report_date DESC);

-- IM 机器人绑定关系 (V027)
CREATE TABLE IF NOT EXISTS im_bot_bindings (
    id           BIGSERIAL PRIMARY KEY,
    platform     TEXT NOT NULL,
    im_user_id   TEXT NOT NULL,
    mf_user_id   BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    scope        TEXT NOT NULL DEFAULT 'readonly',
    enabled      SMALLINT NOT NULL DEFAULT 1,
    created_at   TIMESTAMPTZ NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(platform, im_user_id)
);

CREATE INDEX IF NOT EXISTS idx_im_bindings_mf ON im_bot_bindings(mf_user_id);

-- 定时任务调度中心与运行日志 (V029, V030)
CREATE TABLE IF NOT EXISTS scheduled_jobs (
    id                  BIGSERIAL PRIMARY KEY,
    user_id             BIGINT NOT NULL,
    name                VARCHAR(128) NOT NULL,
    description         TEXT DEFAULT '',
    job_type            VARCHAR(32) NOT NULL,
    trigger_type        VARCHAR(32) NOT NULL,
    trigger_config      TEXT NOT NULL,
    payload_config      TEXT NOT NULL,
    delivery_channel    VARCHAR(32) NOT NULL DEFAULT 'user_default',
    delivery_config     TEXT DEFAULT '{}',
    enabled             INTEGER NOT NULL DEFAULT 1,
    is_builtin          INTEGER NOT NULL DEFAULT 0,
    last_run_at         VARCHAR(32) DEFAULT '',
    last_run_status     VARCHAR(16) DEFAULT '',
    last_run_duration_ms INTEGER DEFAULT 0,
    next_run_at         VARCHAR(32) DEFAULT '',
    created_at          TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at          TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_scheduled_jobs_user_enabled 
    ON scheduled_jobs(user_id, enabled);

CREATE INDEX IF NOT EXISTS idx_scheduled_jobs_builtin 
    ON scheduled_jobs(is_builtin);

CREATE TABLE IF NOT EXISTS user_notification_channels (
    id                  BIGSERIAL PRIMARY KEY,
    user_id             BIGINT NOT NULL UNIQUE,
    channel_type        VARCHAR(32) NOT NULL,
    channel_name        VARCHAR(64) NOT NULL DEFAULT '个人微信',
    webhook_url         TEXT DEFAULT '',
    secret_key          TEXT DEFAULT '',
    is_active           INTEGER NOT NULL DEFAULT 1,
    created_at          TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at          TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS job_run_logs (
    id                  BIGSERIAL PRIMARY KEY,
    job_id              BIGINT NOT NULL REFERENCES scheduled_jobs(id) ON DELETE CASCADE,
    user_id             BIGINT NOT NULL,
    started_at          TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
    completed_at        TIMESTAMP,
    status              VARCHAR(16) NOT NULL,
    duration_ms         INTEGER NOT NULL DEFAULT 0,
    trigger_reason      VARCHAR(64) NOT NULL,
    output_summary      TEXT DEFAULT '',
    error_message       TEXT DEFAULT '',
    notification_status VARCHAR(16) DEFAULT 'none',
    notif_sync_sent     INTEGER NOT NULL DEFAULT 0,
    notif_sync_failed   INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_job_run_logs_job_id 
    ON job_run_logs(job_id, started_at DESC);

CREATE INDEX IF NOT EXISTS idx_job_run_logs_user_started 
    ON job_run_logs(user_id, started_at DESC);



-- V031: 账户级与字段级 RBAC 细粒度权限控制表 (PostgreSQL)
CREATE TABLE IF NOT EXISTS account_permissions (
    id               BIGSERIAL PRIMARY KEY,
    ledger_id        BIGINT NOT NULL REFERENCES ledgers(id) ON DELETE CASCADE,
    account_id       BIGINT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
    user_id          BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    permission_level VARCHAR(32) NOT NULL CHECK(permission_level IN ('none', 'viewer', 'operator', 'manager')),
    mask_balance     INTEGER NOT NULL DEFAULT 0,
    mask_account_no  INTEGER NOT NULL DEFAULT 0,
    created_at       TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at       TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    UNIQUE (ledger_id, account_id, user_id)
);

CREATE INDEX IF NOT EXISTS idx_account_perm_user_ledger 
    ON account_permissions(user_id, ledger_id);

CREATE INDEX IF NOT EXISTS idx_account_perm_account 
    ON account_permissions(account_id, user_id);

-- V033: 异步后台任务表 (PostgreSQL)
CREATE TABLE IF NOT EXISTS async_tasks (
    id            BIGSERIAL PRIMARY KEY,
    user_id       BIGINT NOT NULL,
    ledger_id     BIGINT NOT NULL DEFAULT 0,
    task_type     VARCHAR(64) NOT NULL,
    status        VARCHAR(16) NOT NULL CHECK(status IN ('pending', 'running', 'completed', 'failed')),
    progress      INTEGER NOT NULL DEFAULT 0,
    message       TEXT NOT NULL DEFAULT '',
    result_json   TEXT NOT NULL DEFAULT '',
    error_message TEXT NOT NULL DEFAULT '',
    dedupe_key    VARCHAR(128) NOT NULL DEFAULT '',
    created_at    TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
    started_at    VARCHAR(32) NOT NULL DEFAULT '',
    completed_at  VARCHAR(32) NOT NULL DEFAULT '',
    updated_at    TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_async_tasks_user_status
    ON async_tasks(user_id, status, created_at DESC);

CREATE INDEX IF NOT EXISTS idx_async_tasks_dedupe
    ON async_tasks(user_id, dedupe_key, status);

-- V035 + V038: iLink 机器人独立实例与推送 Outbox (PostgreSQL)
CREATE TABLE IF NOT EXISTS im_bot_instances (
    id                         BIGSERIAL PRIMARY KEY,
    mf_user_id                 BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    platform                   TEXT NOT NULL DEFAULT 'wechat',
    adapter                    TEXT NOT NULL DEFAULT 'ilink',
    ilink_bot_id               TEXT,
    ilink_user_id              TEXT,
    im_user_id                 TEXT,
    status                     TEXT NOT NULL DEFAULT 'pending_login',
    qr_content                 TEXT,
    qr_expires_at              TIMESTAMPTZ,
    login_epoch                INTEGER NOT NULL DEFAULT 0,
    pending_verify_code        TEXT,
    pending_verify_expires_at  TIMESTAMPTZ,
    verify_attempts            INTEGER NOT NULL DEFAULT 0,
    enabled                    INTEGER NOT NULL DEFAULT 1,
    last_error                 TEXT,
    last_seen_at               TIMESTAMPTZ,
    last_inbound_at            TIMESTAMPTZ,
    capability                 TEXT NOT NULL DEFAULT 'readonly',
    created_at                 TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at                 TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    UNIQUE(mf_user_id, platform, adapter)
);

CREATE UNIQUE INDEX IF NOT EXISTS idx_im_instances_platform_im_user
    ON im_bot_instances(platform, im_user_id) WHERE im_user_id IS NOT NULL;
CREATE UNIQUE INDEX IF NOT EXISTS idx_im_instances_platform_bot
    ON im_bot_instances(platform, ilink_bot_id) WHERE ilink_bot_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS idx_im_instances_user ON im_bot_instances(mf_user_id);

CREATE TABLE IF NOT EXISTS im_push_outbox (
    id                 BIGSERIAL PRIMARY KEY,
    instance_id        BIGINT NOT NULL REFERENCES im_bot_instances(id) ON DELETE CASCADE,
    mf_user_id         BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    job_run_log_id     BIGINT REFERENCES job_run_logs(id) ON DELETE SET NULL,
    kind               VARCHAR(16) NOT NULL DEFAULT 'scheduler',
    title              TEXT NOT NULL,
    content            TEXT NOT NULL,
    status             VARCHAR(16) NOT NULL DEFAULT 'pending',
    attempts           INTEGER NOT NULL DEFAULT 0,
    max_attempts       INTEGER NOT NULL DEFAULT 5,
    lease_until_ts     BIGINT NOT NULL DEFAULT 0,
    next_attempt_at_ts BIGINT NOT NULL DEFAULT 0,
    expires_at_ts      BIGINT NOT NULL,
    last_error         TEXT NOT NULL DEFAULT '',
    created_at         TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at         TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_im_push_outbox_claim
    ON im_push_outbox(instance_id, status, next_attempt_at_ts);
CREATE INDEX IF NOT EXISTS idx_im_push_outbox_expires
    ON im_push_outbox(status, expires_at_ts);
CREATE INDEX IF NOT EXISTS idx_im_push_outbox_job_log
    ON im_push_outbox(job_run_log_id) WHERE job_run_log_id IS NOT NULL;

-- V039: iLink 微信对话记账能力开关与短码确认草案 (PostgreSQL)
CREATE TABLE IF NOT EXISTS im_pending_actions (
    code         TEXT PRIMARY KEY,
    user_id      BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    session_id   BIGINT NOT NULL,
    action_type  TEXT NOT NULL DEFAULT 'daily_expense',
    draft_token  TEXT NOT NULL,
    args_json    TEXT NOT NULL,
    expires_at   BIGINT NOT NULL,
    consumed_at  BIGINT,
    created_at   TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_im_pending_actions_user
    ON im_pending_actions(user_id, expires_at);

-- V043: 主动式财务洞察忽略状态与每日高优推送偏好 (PostgreSQL)
CREATE TABLE IF NOT EXISTS ai_insight_dismissals (
    id           BIGSERIAL PRIMARY KEY,
    user_id      BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id    BIGINT NOT NULL DEFAULT 0,
    fingerprint  TEXT NOT NULL,
    snooze_until TEXT NOT NULL,
    created_at   TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, fingerprint)
);

CREATE INDEX IF NOT EXISTS idx_ai_insight_dismissals_lookup
    ON ai_insight_dismissals(user_id, ledger_id, snooze_until);

CREATE TABLE IF NOT EXISTS ai_insight_push_prefs (
    user_id                BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id              BIGINT NOT NULL DEFAULT 0,
    enabled                INTEGER NOT NULL DEFAULT 0,
    min_severity           TEXT NOT NULL DEFAULT 'warning' CHECK (min_severity IN ('warning', 'critical')),
    last_push_date         TEXT NOT NULL DEFAULT '',
    last_fingerprints_hash TEXT NOT NULL DEFAULT '',
    updated_at             TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY(user_id, ledger_id)
);

-- V044 + V053: 长期个人财务记忆与向量同步 Outbox 队列 (PostgreSQL)
CREATE TABLE IF NOT EXISTS ai_user_memories (
    id                BIGSERIAL PRIMARY KEY,
    user_id           BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id         BIGINT NOT NULL DEFAULT 0,
    kind              TEXT NOT NULL CHECK (kind IN ('profile', 'preference', 'rule', 'fact')),
    memory_key        TEXT NOT NULL,
    title             TEXT NOT NULL DEFAULT '',
    content           TEXT NOT NULL,
    source            TEXT NOT NULL DEFAULT 'user' CHECK (source IN ('user', 'ai')),
    pinned            INTEGER NOT NULL DEFAULT 0,
    enabled           INTEGER NOT NULL DEFAULT 1,
    status            TEXT NOT NULL DEFAULT 'active',
    locked            INTEGER NOT NULL DEFAULT 0,
    expires_at        TEXT,
    source_session_id BIGINT NOT NULL DEFAULT 0,
    hit_count         BIGINT NOT NULL DEFAULT 0,
    last_hit_at       TEXT,
    embedding_model   TEXT NOT NULL DEFAULT '',
    embedding_dim     INTEGER NOT NULL DEFAULT 0,
    linked_entity_type TEXT NOT NULL DEFAULT '',
    linked_entity_id  BIGINT NOT NULL DEFAULT 0,
    stale_reason      TEXT NOT NULL DEFAULT '',
    created_at        TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at        TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, memory_key)
);

CREATE INDEX IF NOT EXISTS idx_ai_user_memories_lookup
    ON ai_user_memories(user_id, ledger_id, enabled, pinned, updated_at);

CREATE INDEX IF NOT EXISTS idx_ai_user_memories_status_exp
    ON ai_user_memories(user_id, status, enabled, pinned, updated_at);

CREATE TABLE IF NOT EXISTS budgets (
    id                  BIGSERIAL PRIMARY KEY,
    user_id             BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id           BIGINT NOT NULL DEFAULT 0,
    category_id         BIGINT NOT NULL DEFAULT 0,
    monthly_limit       NUMERIC(20,4) NOT NULL CHECK (monthly_limit > 0),
    alert_threshold_pct NUMERIC(10,4) NOT NULL DEFAULT 80.0,
    note                TEXT NOT NULL DEFAULT '',
    created_at          TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at          TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, category_id)
);

CREATE INDEX IF NOT EXISTS idx_budgets_lookup
    ON budgets(user_id, ledger_id);

-- V045: 持仓每日盈亏明细与净值估算元数据 (PostgreSQL)
CREATE TABLE IF NOT EXISTS holding_daily_pnl (
    id                BIGSERIAL PRIMARY KEY,
    user_id           BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id         BIGINT NOT NULL DEFAULT 0,
    asset_id          BIGINT NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
    pnl_date          TEXT NOT NULL,
    quantity          NUMERIC(28,8) NOT NULL DEFAULT 0,
    prev_net_value    NUMERIC(28,8) NOT NULL DEFAULT 0,
    net_value         NUMERIC(28,8) NOT NULL DEFAULT 0,
    prev_market_value DECIMAL(18,2) NOT NULL DEFAULT 0,
    market_value      DECIMAL(18,2) NOT NULL DEFAULT 0,
    daily_pnl         DECIMAL(18,2) NOT NULL DEFAULT 0,
    daily_pnl_pct     NUMERIC(18,4) NOT NULL DEFAULT 0,
    currency          TEXT NOT NULL DEFAULT 'CNY',
    fx_rate_to_cny    DECIMAL(18,6) NOT NULL DEFAULT 1.0,
    daily_pnl_cny     DECIMAL(18,2) NOT NULL DEFAULT 0,
    is_estimated      INTEGER NOT NULL DEFAULT 0,
    is_opening_day    INTEGER NOT NULL DEFAULT 0,
    updated_at        TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, asset_id, pnl_date)
);

CREATE INDEX IF NOT EXISTS idx_holding_daily_pnl_user_date
    ON holding_daily_pnl(user_id, ledger_id, pnl_date DESC);

CREATE INDEX IF NOT EXISTS idx_holding_daily_pnl_asset_date
    ON holding_daily_pnl(asset_id, pnl_date DESC);

-- V050: 站内消息中心 (PostgreSQL)
CREATE TABLE IF NOT EXISTS notifications (
    id          BIGSERIAL PRIMARY KEY,
    user_id     BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id   BIGINT NOT NULL DEFAULT 0,
    category    TEXT NOT NULL DEFAULT 'system',
    severity    TEXT NOT NULL DEFAULT 'info',
    title       TEXT NOT NULL,
    content     TEXT NOT NULL DEFAULT '',
    action_url  TEXT NOT NULL DEFAULT '',
    dedup_key   TEXT NOT NULL DEFAULT '',
    is_read     INTEGER NOT NULL DEFAULT 0,
    read_at     TIMESTAMPTZ,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_notifications_user_read_created
    ON notifications(user_id, is_read, created_at DESC);

CREATE INDEX IF NOT EXISTS idx_notifications_user_category_created
    ON notifications(user_id, category, created_at DESC);

CREATE UNIQUE INDEX IF NOT EXISTS idx_notifications_user_dedup
    ON notifications(user_id, dedup_key) WHERE dedup_key != '';

-- V053: AI 长期记忆向量同步 Outbox 队列 (PostgreSQL)
CREATE TABLE IF NOT EXISTS ai_memory_sync_outbox (
    id           BIGSERIAL PRIMARY KEY,
    user_id      BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    memory_id    BIGINT NOT NULL DEFAULT 0,
    op           TEXT NOT NULL CHECK (op IN ('upsert', 'delete', 'purge_user')),
    payload_json TEXT NOT NULL DEFAULT '',
    attempts     INTEGER NOT NULL DEFAULT 0,
    last_error   TEXT NOT NULL DEFAULT '',
    created_at   TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
    updated_at   TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_ai_memory_outbox_pending
    ON ai_memory_sync_outbox(attempts, id);

CREATE INDEX IF NOT EXISTS idx_ai_memory_outbox_user
    ON ai_memory_sync_outbox(user_id);

-- V056: 市场指数历史行情与目标资产配置表 (PostgreSQL)
CREATE TABLE IF NOT EXISTS market_index_history (
    id BIGSERIAL PRIMARY KEY,
    symbol TEXT NOT NULL,
    price_date TEXT NOT NULL,
    close_price DOUBLE PRECISION NOT NULL,
    prev_close DOUBLE PRECISION NOT NULL DEFAULT 0,
    currency TEXT NOT NULL DEFAULT 'CNY',
    updated_at TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(symbol, price_date)
);

CREATE INDEX IF NOT EXISTS idx_market_index_history_sym_date
    ON market_index_history(symbol, price_date);

CREATE TABLE IF NOT EXISTS target_allocations (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL,
    ledger_id BIGINT NOT NULL DEFAULT 0,
    dimension TEXT NOT NULL,
    bucket_key TEXT NOT NULL,
    target_weight DOUBLE PRECISION NOT NULL,
    created_at TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP,
    UNIQUE(user_id, ledger_id, dimension, bucket_key)
);

CREATE INDEX IF NOT EXISTS idx_target_allocations_user_dim
    ON target_allocations(user_id, ledger_id, dimension);

-- V058: 增量同步 updated_at 字段与删除墓碑表 sync_tombstones (PostgreSQL)
CREATE TABLE IF NOT EXISTS sync_tombstones (
    id BIGSERIAL PRIMARY KEY,
    user_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ledger_id BIGINT NOT NULL DEFAULT 0,
    table_name TEXT NOT NULL,
    record_id BIGINT NOT NULL,
    deleted_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
);

CREATE INDEX IF NOT EXISTS idx_sync_tombstones_scope_time
    ON sync_tombstones(user_id, ledger_id, deleted_at);

CREATE INDEX IF NOT EXISTS idx_sync_tombstones_table_rec
    ON sync_tombstones(table_name, record_id);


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
