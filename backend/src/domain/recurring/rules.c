#include "domain/recurring/rules.h"
#include <stdio.h>
#include <string.h>

bool
mf_recurring_is_valid_bill_type(const char* bill_type)
{
    if (!bill_type || !bill_type[0]) {
        return false;
    }
    return strcmp(bill_type, "subscription") == 0 ||
           strcmp(bill_type, "recurring_expense") == 0 ||
           strcmp(bill_type, "loan") == 0 ||
           strcmp(bill_type, "installment") == 0 ||
           strcmp(bill_type, "credit_card_bill") == 0;
}

bool
mf_recurring_requires_liability(const char* bill_type)
{
    if (!bill_type) {
        return false;
    }
    return strcmp(bill_type, "loan") == 0 || strcmp(bill_type, "installment") == 0 ||
           strcmp(bill_type, "credit_card_bill") == 0;
}

bool
mf_recurring_supports_amortization(const char* bill_type)
{
    if (!bill_type) {
        return false;
    }
    return strcmp(bill_type, "loan") == 0 || strcmp(bill_type, "installment") == 0;
}

bool
mf_recurring_is_valid_status(const char* status)
{
    if (!status || !status[0]) {
        return false;
    }
    return strcmp(status, "active") == 0 || strcmp(status, "paused") == 0 ||
           strcmp(status, "completed") == 0 || strcmp(status, "archived") == 0;
}

int
mf_recurring_rule_validate_and_normalize(mf_recurring_bill_t* bill,
                                         char*                err_buf,
                                         size_t               err_len)
{
    if (!bill) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "Recurring bill is NULL");
        }
        return -1;
    }
    if (bill->user_id <= 0) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "Invalid user_id");
        }
        return -1;
    }
    if (!bill->name[0]) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "Bill name cannot be empty");
        }
        return -1;
    }
    if (!mf_recurring_is_valid_bill_type(bill->bill_type)) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "Invalid bill_type");
        }
        return -1;
    }
    if (bill->funding_asset_id <= 0) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "funding_asset_id must be valid");
        }
        return -1;
    }
    if (mf_recurring_requires_liability(bill->bill_type) && bill->liability_asset_id <= 0) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "liability_asset_id is required for liability bills");
        }
        return -1;
    }
    if (bill->liability_asset_id > 0 && bill->liability_asset_id == bill->funding_asset_id) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "funding_asset_id and liability_asset_id cannot match");
        }
        return -1;
    }
    if (!mf_amort_is_valid_frequency(bill->frequency)) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "Invalid frequency");
        }
        return -1;
    }
    if (bill->day_of_period < 1 || bill->day_of_period > 31) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "day_of_period must be between 1 and 31");
        }
        return -1;
    }
    if ((strcmp(bill->frequency, "weekly") == 0 || strcmp(bill->frequency, "biweekly") == 0) &&
        bill->day_of_period > 7) {
        bill->day_of_period = 1;
    }
    if (bill->statement_day < 0 || bill->statement_day > 31) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "statement_day must be between 0 and 31");
        }
        return -1;
    }
    if (bill->lead_days < 0 || bill->lead_days > 30) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "lead_days must be between 0 and 30");
        }
        return -1;
    }
    if (!bill->start_date[0]) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "start_date cannot be empty");
        }
        return -1;
    }
    char test_ymd[16];
    if (mf_amort_next_due_date(bill->start_date, bill->frequency, bill->day_of_period, 0, test_ymd,
                               sizeof(test_ymd)) != 0) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "Invalid start_date format (expected YYYY-MM-DD)");
        }
        return -1;
    }
    if (bill->end_date[0] && strcmp(bill->end_date, bill->start_date) < 0) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "end_date cannot precede start_date");
        }
        return -1;
    }

    if (strcmp(bill->bill_type, "credit_card_bill") == 0) {
        /* 信用卡账单金额每月浮动，强制人工确认后再入账 */
        bill->auto_post = false;
        snprintf(bill->amortization_method, sizeof(bill->amortization_method), "none");
        if (money_is_negative(bill->amount)) {
            if (err_buf && err_len) {
                snprintf(err_buf, err_len, "amount cannot be negative");
            }
            return -1;
        }
    } else {
        if (!money_is_positive(bill->amount)) {
            if (err_buf && err_len) {
                snprintf(err_buf, err_len, "amount must be positive");
            }
            return -1;
        }
    }

    mf_amort_method_t method = MF_AMORT_NONE;
    if (!mf_amort_method_from_str(bill->amortization_method, &method)) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "Invalid amortization_method");
        }
        return -1;
    }

    if (mf_recurring_supports_amortization(bill->bill_type)) {
        if (bill->total_periods < 1 || bill->total_periods > MF_AMORT_MAX_PERIODS) {
            if (err_buf && err_len) {
                snprintf(err_buf, err_len, "total_periods must be between 1 and 600");
            }
            return -1;
        }
        if (method == MF_AMORT_NONE) {
            method = MF_AMORT_EQUAL_INSTALLMENT;
            snprintf(bill->amortization_method,
                     sizeof(bill->amortization_method),
                     "%s",
                     mf_amort_method_to_str(method));
        }
        if (decimal_is_negative(bill->annual_rate_pct) ||
            decimal_cmp(bill->annual_rate_pct, decimal_from_int(100)) > 0) {
            if (err_buf && err_len) {
                snprintf(err_buf, err_len, "annual_rate_pct must be between 0 and 100");
            }
            return -1;
        }
    } else {
        snprintf(bill->amortization_method, sizeof(bill->amortization_method), "none");
        bill->annual_rate_pct = decimal_zero();
        if (bill->total_periods < 0 || bill->total_periods > MF_AMORT_MAX_PERIODS) {
            if (err_buf && err_len) {
                snprintf(err_buf, err_len, "total_periods out of range");
            }
            return -1;
        }
    }

    if (bill->completed_periods < 0 ||
        (bill->total_periods > 0 && bill->completed_periods > bill->total_periods)) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "completed_periods cannot exceed total_periods");
        }
        return -1;
    }

    if (!bill->status[0]) {
        snprintf(bill->status, sizeof(bill->status), "active");
    }
    if (!mf_recurring_is_valid_status(bill->status)) {
        if (err_buf && err_len) {
            snprintf(err_buf, err_len, "Invalid status");
        }
        return -1;
    }
    if (!bill->tag_ids_json[0]) {
        snprintf(bill->tag_ids_json, sizeof(bill->tag_ids_json), "[]");
    }
    return 0;
}

int
mf_recurring_rule_init_progress(mf_recurring_bill_t* bill, money_t override_remaining)
{
    if (!bill) {
        return -1;
    }
    if (mf_amort_next_due_date(bill->start_date,
                               bill->frequency,
                               bill->day_of_period,
                               bill->completed_periods,
                               bill->next_due_date,
                               sizeof(bill->next_due_date)) != 0) {
        return -1;
    }

    if (bill->total_periods > 0 && bill->completed_periods >= bill->total_periods) {
        bill->remaining_principal = money_zero(bill->currency);
        snprintf(bill->status, sizeof(bill->status), "completed");
        return 0;
    }

    if (!mf_recurring_supports_amortization(bill->bill_type)) {
        bill->remaining_principal = money_zero(bill->currency);
        return 0;
    }

    if (money_is_positive(override_remaining)) {
        bill->remaining_principal = override_remaining;
        return 0;
    }

    if (bill->completed_periods == 0) {
        bill->remaining_principal = bill->amount;
        return 0;
    }

    mf_amort_method_t method = MF_AMORT_EQUAL_INSTALLMENT;
    mf_amort_method_from_str(bill->amortization_method, &method);

    mf_amort_params_t params = {
        .principal = bill->amount,
        .annual_rate_pct = bill->annual_rate_pct,
        .total_periods = bill->total_periods,
        .method = method,
        .day_of_period = bill->day_of_period,
    };
    snprintf(params.start_date, sizeof(params.start_date), "%s", bill->start_date);
    snprintf(params.frequency, sizeof(params.frequency), "%s", bill->frequency);

    mf_amort_period_t rows[MF_AMORT_MAX_PERIODS];
    size_t            cnt = 0;
    if (mf_amort_generate_schedule(&params, rows, MF_AMORT_MAX_PERIODS, &cnt, NULL) != 0 ||
        (size_t)bill->completed_periods > cnt) {
        return -1;
    }
    bill->remaining_principal = rows[bill->completed_periods - 1].remaining_principal;
    return 0;
}

int
mf_recurring_rule_calc_next_period(const mf_recurring_bill_t* bill,
                                   money_t                    suggested_card_debt,
                                   mf_amort_period_t*         out_period)
{
    if (!bill || !out_period) {
        return -1;
    }
    memset(out_period, 0, sizeof(*out_period));
    int next_no = bill->completed_periods + 1;
    out_period->period_no = next_no;
    snprintf(out_period->due_date, sizeof(out_period->due_date), "%s", bill->next_due_date);

    if (strcmp(bill->bill_type, "credit_card_bill") == 0) {
        money_t amt = money_is_positive(suggested_card_debt) ? suggested_card_debt : bill->amount;
        out_period->principal = money_abs(amt);
        out_period->interest = money_zero(bill->currency);
        out_period->fee = money_zero(bill->currency);
        out_period->total = out_period->principal;
        out_period->remaining_principal = money_zero(bill->currency);
        return 0;
    }

    if (!mf_recurring_supports_amortization(bill->bill_type)) {
        out_period->principal = money_zero(bill->currency);
        out_period->interest = money_zero(bill->currency);
        out_period->fee = bill->amount;
        out_period->total = bill->amount;
        out_period->remaining_principal = money_zero(bill->currency);
        return 0;
    }

    int rem_periods = bill->total_periods - bill->completed_periods;
    if (rem_periods < 1) {
        return -1;
    }

    mf_amort_method_t method = MF_AMORT_EQUAL_INSTALLMENT;
    mf_amort_method_from_str(bill->amortization_method, &method);

    mf_amort_params_t params = {
        .principal = bill->amount,
        .annual_rate_pct = bill->annual_rate_pct,
        .total_periods = bill->total_periods,
        .method = method,
        .day_of_period = bill->day_of_period,
    };
    snprintf(params.start_date, sizeof(params.start_date), "%s", bill->start_date);
    snprintf(params.frequency, sizeof(params.frequency), "%s", bill->frequency);

    money_t rem = money_is_positive(bill->remaining_principal) ? bill->remaining_principal
                                                               : bill->amount;
    if (mf_amort_calc_period(&params, next_no, rem, rem_periods, out_period) != 0) {
        return -1;
    }
    snprintf(out_period->due_date, sizeof(out_period->due_date), "%s", bill->next_due_date);
    return 0;
}

int
mf_recurring_rule_advance_after_post(mf_recurring_bill_t* bill,
                                     money_t              posted_principal,
                                     bool                 skipped)
{
    if (!bill) {
        return -1;
    }
    bill->completed_periods += 1;

    if (!skipped && mf_recurring_supports_amortization(bill->bill_type) &&
        money_is_positive(posted_principal)) {
        money_t next_rem;
        if (money_sub(bill->remaining_principal, posted_principal, &next_rem) == DECIMAL_OK) {
            bill->remaining_principal =
                money_is_negative(next_rem) ? money_zero(bill->currency) : next_rem;
        }
    }

    char next_ymd[16];
    if (mf_amort_next_due_date(bill->next_due_date,
                               bill->frequency,
                               bill->day_of_period,
                               1,
                               next_ymd,
                               sizeof(next_ymd)) != 0) {
        return -1;
    }
    snprintf(bill->next_due_date, sizeof(bill->next_due_date), "%s", next_ymd);

    if ((bill->total_periods > 0 && bill->completed_periods >= bill->total_periods) ||
        (bill->end_date[0] && strcmp(bill->next_due_date, bill->end_date) > 0)) {
        snprintf(bill->status, sizeof(bill->status), "completed");
    }
    return 0;
}
