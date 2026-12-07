#pragma once

#include "core/financial/amortization.h"
#include "core/financial/currency.h"
#include "core/financial/decimal.h"
#include "core/financial/money.h"
#include <stdbool.h>
#include <stdint.h>

/**
 * @file entity.h
 * @brief 支出侧周期账单、订阅与负债摊还领域实体（Zero external deps）
 */

typedef struct mf_recurring_bill {
    int64_t    id;
    int64_t    user_id;
    int64_t    ledger_id;
    char       name[128];
    char       bill_type[32]; /**< subscription | recurring_expense | loan | installment | credit_card_bill */
    int64_t    funding_asset_id;
    int64_t    liability_asset_id;
    int64_t    category_id;
    char       tag_ids_json[256];
    currency_t currency;
    money_t    amount;              /**< 订阅=每期额；贷款/分期=原始本金；信用卡=参考额(可0) */
    money_t    remaining_principal; /**< 贷款/分期当前剩余本金 */
    char       amortization_method[32];
    decimal_t  annual_rate_pct;
    int        total_periods;
    int        completed_periods;
    char       frequency[24];
    int        day_of_period;
    int        statement_day;
    char       start_date[16];
    char       end_date[16];
    char       next_due_date[16];
    int        lead_days;
    bool       auto_post;
    char       status[24]; /**< active | paused | completed | archived */
    char       idempotency_key[128];
    char       note[256];
    char       created_at[64];
    char       updated_at[64];
} mf_recurring_bill_t;

typedef struct mf_recurring_occurrence {
    int64_t id;
    int64_t bill_id;
    int64_t user_id;
    int64_t ledger_id;
    int     period_no;
    char    period_date[16];
    money_t principal_amount;
    money_t interest_amount;
    money_t fee_amount;
    money_t total_amount;
    money_t actual_amount;
    char    status[24]; /**< pending | confirmed | auto_posted | skipped */
    int64_t expense_id;
    int64_t transfer_id;
    char    idempotency_key[128];
    char    last_error[256];
    char    executed_at[64];
    char    created_at[64];
    char    updated_at[64];
} mf_recurring_occurrence_t;
