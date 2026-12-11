#pragma once

#include "core/financial/decimal.h"
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    MF_BUDGET_MONTHLY = 0,
    MF_BUDGET_YEARLY,
    MF_BUDGET_CUSTOM
} mf_budget_period_t;

typedef struct {
    int64_t id;
    int64_t user_id;
    int64_t ledger_id;
    int64_t category_id;
    char    monthly_limit_str[64];
    char    alert_threshold_pct_str[16];
    mf_budget_period_t period;
    char    custom_start[24];
    char    custom_end[24];
    char    note[256];
    char    created_at[64];
    char    updated_at[64];
} mf_budget_t;

typedef struct {
    int64_t   budget_id;
    int64_t   category_id;
    char      period_start[24];
    char      period_end[24];
    decimal_t limit_amount;
    decimal_t spent_amount;
    double    spent_pct;
    double    alert_threshold_pct;
    int       alert_fired;
    int       remaining_days;
    double    daily_pace_limit;
    double    actual_daily_pace;
} mf_budget_progress_t;

typedef struct {
    int     alert_needed;
    char    alert_title[256];
    char    alert_content[1024];
    char    alert_severity[16];
    int64_t budget_id;
    int64_t category_id;
    double  spent_pct;
} mf_budget_check_result_t;
