-- V049__daily_expense_datetime.sql (SQLite)
--
-- SQLite date/time columns use TEXT affinity: both DATE and TIMESTAMP accept
-- "YYYY-MM-DD" and "YYYY-MM-DD HH:MM:SS" verbatim, so no data rewrite is needed.
-- This migration exists to keep SQLite and PostgreSQL version numbers aligned
-- for the csilk migration engine.

-- No-op: existing date-only values remain valid and sort before timed values
-- on the same day ("2026-10-01" < "2026-10-01 14:35:20").
