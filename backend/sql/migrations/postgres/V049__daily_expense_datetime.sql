-- V049__daily_expense_datetime.sql (PostgreSQL)
--
-- Widen daily_expenses.expense_date from DATE to TIMESTAMP so bookkeeping
-- entries can carry an optional time component. Existing date-only rows are
-- converted to midnight of the same day, so no precision is lost.

ALTER TABLE daily_expenses
    ALTER COLUMN expense_date TYPE TIMESTAMP USING expense_date::timestamp;
