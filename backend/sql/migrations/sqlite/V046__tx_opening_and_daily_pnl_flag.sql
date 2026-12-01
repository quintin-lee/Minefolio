-- V046: 交易期初建仓标记与每日盈亏建仓日标记 (SQLite)
ALTER TABLE transactions ADD COLUMN is_opening INTEGER NOT NULL DEFAULT 0;
ALTER TABLE holding_daily_pnl ADD COLUMN is_opening_day INTEGER NOT NULL DEFAULT 0;
