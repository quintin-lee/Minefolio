-- V047__decimal_precision_column_alignment.sql (PostgreSQL)
--
-- ADR-006: Align financial and FX columns in PostgreSQL from IEEE-754
-- DOUBLE PRECISION (and 4-decimal DECIMAL) to exact NUMERIC types.

ALTER TABLE asset_price_history
    ALTER COLUMN price TYPE NUMERIC(28,8),
    ALTER COLUMN prev_price TYPE NUMERIC(28,8);

ALTER TABLE holding_daily_pnl
    ALTER COLUMN quantity TYPE NUMERIC(28,8),
    ALTER COLUMN prev_net_value TYPE NUMERIC(28,8),
    ALTER COLUMN net_value TYPE NUMERIC(28,8);

ALTER TABLE savings_goals
    ALTER COLUMN target_amount TYPE NUMERIC(20,4),
    ALTER COLUMN current_amount TYPE NUMERIC(20,4);

ALTER TABLE dca_plans
    ALTER COLUMN amount TYPE NUMERIC(20,4),
    ALTER COLUMN target_profit_rate TYPE NUMERIC(18,6),
    ALTER COLUMN target_total_amount TYPE NUMERIC(20,4);

ALTER TABLE dca_executions
    ALTER COLUMN planned_amount TYPE NUMERIC(20,4),
    ALTER COLUMN actual_amount TYPE NUMERIC(20,4),
    ALTER COLUMN executed_price TYPE NUMERIC(28,8),
    ALTER COLUMN executed_quantity TYPE NUMERIC(28,8);

ALTER TABLE cashflow_schedules
    ALTER COLUMN expected_amount TYPE NUMERIC(20,4);

ALTER TABLE exchange_rates
    ALTER COLUMN rate TYPE NUMERIC(18,6);

ALTER TABLE exchange_rate_history
    ALTER COLUMN rate TYPE NUMERIC(18,6);

ALTER TABLE transactions
    ALTER COLUMN fx_rate_to_cny TYPE NUMERIC(18,6);

ALTER TABLE market_indices
    ALTER COLUMN current_price TYPE NUMERIC(20,4),
    ALTER COLUMN change_amount TYPE NUMERIC(20,4),
    ALTER COLUMN change_percent TYPE NUMERIC(20,4),
    ALTER COLUMN prev_close TYPE NUMERIC(20,4),
    ALTER COLUMN open_price TYPE NUMERIC(20,4),
    ALTER COLUMN high_price TYPE NUMERIC(20,4),
    ALTER COLUMN low_price TYPE NUMERIC(20,4);

ALTER TABLE budgets
    ALTER COLUMN monthly_limit TYPE NUMERIC(20,4),
    ALTER COLUMN alert_threshold_pct TYPE NUMERIC(10,4);
