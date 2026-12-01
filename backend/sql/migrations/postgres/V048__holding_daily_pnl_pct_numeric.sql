-- V048__holding_daily_pnl_pct_numeric.sql (PostgreSQL)
--
-- Align holding_daily_pnl.daily_pnl_pct from DECIMAL(10,4) to NUMERIC(18,4)
-- to match fixed-point percentage_t boundary storage without float precision loss.

ALTER TABLE holding_daily_pnl
    ALTER COLUMN daily_pnl_pct TYPE NUMERIC(18,4);
