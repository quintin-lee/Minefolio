#pragma once

#include <stdbool.h>
#include <stdint.h>

/**
 * @file commands.h
 * @brief 周期账单、订阅与负债摊还用例命令（ADR-006 纯十进制字符串边界）
 */

typedef struct {
    int64_t     user_id;
    int64_t     ledger_id;
    int64_t     funding_asset_id;
    int64_t     liability_asset_id;
    int64_t     category_id;
    const char* tag_ids_json;
    const char* name;
    const char* bill_type;
    const char* currency;
    const char* amount_str;
    const char* remaining_principal_str;
    const char* amortization_method;
    const char* annual_rate_pct_str;
    int         total_periods;
    int         completed_periods;
    const char* frequency;
    int         day_of_period;
    int         statement_day;
    const char* start_date;
    const char* end_date;
    int         lead_days;
    bool        auto_post;
    const char* idempotency_key;
    const char* note;
} create_recurring_bill_cmd_t;

typedef struct {
    int64_t     user_id;
    int64_t     ledger_id;
    int64_t     id;
    int64_t     funding_asset_id;
    int64_t     liability_asset_id;
    int64_t     category_id;
    const char* tag_ids_json;
    const char* name;
    const char* bill_type;
    const char* currency;
    const char* amount_str;
    const char* remaining_principal_str;
    const char* amortization_method;
    const char* annual_rate_pct_str;
    int         total_periods;
    int         completed_periods;
    const char* frequency;
    int         day_of_period;
    int         statement_day;
    const char* start_date;
    const char* end_date;
    int         lead_days;
    bool        auto_post;
    const char* status;
    const char* note;
} update_recurring_bill_cmd_t;

typedef struct {
    const char* principal_str;
    const char* currency;
    const char* amortization_method;
    const char* annual_rate_pct_str;
    int         total_periods;
    const char* start_date;
    const char* frequency;
    int         day_of_period;
} preview_amortization_cmd_t;

typedef struct {
    int64_t     user_id;
    int64_t     ledger_id;
    int64_t     occ_id;
    int64_t     funding_asset_id;
    const char* actual_date;
    const char* actual_principal_str;
    const char* actual_interest_str;
    const char* actual_fee_str;
    const char* note;
    bool        is_auto_post;
} confirm_recurring_occ_cmd_t;
