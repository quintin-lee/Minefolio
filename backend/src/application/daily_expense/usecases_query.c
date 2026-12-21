/**
 * @file usecases_query.c
 * @brief 日常收支只读查询与月度聚合用例实现 (Application Daily Expense Query Use Cases)
 */

#include "application/daily_expense/usecases.h"
#include "infrastructure/repositories/daily_expense_repo_impl.h"
#include "core/financial/money.h"
#include "core/financial/currency.h"
#include "services/market/exchange_rate_service.h"
#include "common/db.h"
#include <stdio.h>
#include <string.h>

int
daily_expense_usecase_list_since(csilk_db_pool_t*          pool,
                                 int64_t        user_id,
                                 int64_t        ledger_id,
                                 int64_t        page,
                                 int64_t        page_size,
                                 const char*    expense_type,
                                 const char*    category_id,
                                 const char*    tag_ids,
                                 const char*    start_date,
                                 const char*    end_date,
                                 const char*    updated_since,
                                 csilk_json_t** out_json,
                                 int64_t*       out_total)
{
    return mf_daily_expense_repo_list_since(pool,
                                            user_id,
                                            ledger_id,
                                            page,
                                            page_size,
                                            expense_type,
                                            category_id,
                                            tag_ids,
                                            start_date,
                                            end_date,
                                            updated_since,
                                            out_json,
                                            out_total);
}

int
daily_expense_usecase_list(csilk_db_pool_t*          pool,
                           int64_t        user_id,
                           int64_t        ledger_id,
                           int64_t        page,
                           int64_t        page_size,
                           const char*    expense_type,
                           const char*    category_id,
                           const char*    tag_ids,
                           const char*    start_date,
                           const char*    end_date,
                           csilk_json_t** out_json,
                           int64_t*       out_total)
{
    return mf_daily_expense_repo_list(pool,
                                      user_id,
                                      ledger_id,
                                      page,
                                      page_size,
                                      expense_type,
                                      category_id,
                                      tag_ids,
                                      start_date,
                                      end_date,
                                      out_json,
                                      out_total);
}

int
daily_expense_usecase_monthly(csilk_db_pool_t*                           pool,
                              int64_t                         user_id,
                              int64_t                         ledger_id,
                              int64_t                         year,
                              int64_t                         month,
                              daily_expense_monthly_result_t* out_res,
                              csilk_json_t**                  out_by_category,
                              csilk_json_t**                  out_by_tag,
                              csilk_json_t**                  out_daily)
{
    char date_pattern[32];
    snprintf(date_pattern, sizeof(date_pattern), "%lld-%02d-%%", (long long)year, (int)month);

    /* 1. Monthly totals with currency conversion to base currency (CNY).
       聚合走 128 位定点 money_t（CNY 基准），仅在 DTO 出口转 double，
       消除跨币种 double 累加引入的浮点误差。 */
    csilk_json_t* totals =
        mf_daily_expense_repo_monthly_totals(pool, user_id, ledger_id, date_pattern);
    currency_t base_cur = currency_from_str("CNY");
    money_t    total_income_m = money_zero(base_cur);
    money_t    total_expense_m = money_zero(base_cur);
    if (totals) {
        size_t n = csilk_json_array_size(totals);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* tr = csilk_json_array_get(totals, i);
            const char*         type = csilk_json_get_string(tr, "expense_type");
            const char*         cur_s = csilk_json_get_string(tr, "currency");
            currency_t          cur = currency_from_str(cur_s ? cur_s : "CNY");
            money_t             amt = db_get_money(tr, "amount", cur);
            money_t             conv = exchange_rate_convert_m(amt, base_cur);
            money_t             acc;
            if (type && strcmp(type, "income") == 0) {
                if (money_add(total_income_m, conv, &acc) == DECIMAL_OK) {
                    total_income_m = acc;
                }
            } else if (type && strcmp(type, "expense") == 0) {
                if (money_add(total_expense_m, conv, &acc) == DECIMAL_OK) {
                    total_expense_m = acc;
                }
            }
        }
        csilk_json_free(totals);
    }
    money_t balance_m;
    if (money_sub(total_income_m, total_expense_m, &balance_m) != DECIMAL_OK) {
        balance_m = total_income_m;
    }
    out_res->total_income = total_income_m;
    out_res->total_expense = total_expense_m;
    out_res->balance = balance_m;

    /* 2. By category breakdown with currency conversion */
    csilk_json_t* cat_rows =
        mf_daily_expense_repo_monthly_by_category(pool, user_id, ledger_id, date_pattern);
    csilk_json_t* cat_arr = csilk_json_array();
    if (cat_rows) {
        size_t     n = csilk_json_array_size(cat_rows);
        currency_t base_cur = currency_from_str("CNY");
        typedef struct {
            char    name[128];
            char    expense_type[32];
            money_t amount;
        } cat_item_t;
        cat_item_t cats[128];
        int        cat_count = 0;
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* r = csilk_json_array_get(cat_rows, i);
            const char*         cname = csilk_json_get_string(r, "category_name");
            const char*         type = csilk_json_get_string(r, "expense_type");
            const char*         cur_s = csilk_json_get_string(r, "currency");
            currency_t          cur = currency_from_str(cur_s ? cur_s : "CNY");
            money_t amt = exchange_rate_convert_m(db_get_money(r, "amount", cur), base_cur);
            if (!cname || !type) {
                continue;
            }
            int found = -1;
            for (int k = 0; k < cat_count; k++) {
                if (strcmp(cats[k].name, cname) == 0 && strcmp(cats[k].expense_type, type) == 0) {
                    found = k;
                    break;
                }
            }
            money_t acc;
            if (found >= 0) {
                if (money_add(cats[found].amount, amt, &acc) == DECIMAL_OK) {
                    cats[found].amount = acc;
                }
            } else if (cat_count < 128) {
                strncpy(cats[cat_count].name, cname, sizeof(cats[0].name) - 1);
                cats[cat_count].name[sizeof(cats[0].name) - 1] = '\0';
                strncpy(cats[cat_count].expense_type, type, sizeof(cats[0].expense_type) - 1);
                cats[cat_count].expense_type[sizeof(cats[0].expense_type) - 1] = '\0';
                cats[cat_count].amount = amt;
                cat_count++;
            }
        }
        csilk_json_free(cat_rows);

        /* Sort categories descending by amount */
        for (int i = 0; i < cat_count - 1; i++) {
            for (int j = i + 1; j < cat_count; j++) {
                if (money_cmp(cats[j].amount, cats[i].amount) > 0) {
                    cat_item_t tmp = cats[i];
                    cats[i] = cats[j];
                    cats[j] = tmp;
                }
            }
        }
        double total_income_d = money_to_double(total_income_m);
        double total_expense_d = money_to_double(total_expense_m);
        for (int k = 0; k < cat_count; k++) {
            double amt_d = money_to_double(cats[k].amount);
            double denom =
                (strcmp(cats[k].expense_type, "income") == 0) ? total_income_d : total_expense_d;
            double        pct = denom > 0.0 ? mf_round_to_decimals(amt_d / denom * 100.0, 2) : 0.0;
            csilk_json_t* item = csilk_json_object();
            csilk_json_add_string(item, "category_name", cats[k].name);
            csilk_json_add_string(item, "name", cats[k].name);
            csilk_json_add_string(item, "expense_type", cats[k].expense_type);
            csilk_json_add_number(item, "amount", amt_d);
            csilk_json_add_number(item, "pct", pct);
            csilk_json_array_append(cat_arr, item);
        }
    }
    *out_by_category = cat_arr;

    /* 3. By tag breakdown with currency conversion */
    csilk_json_t* tag_rows =
        mf_daily_expense_repo_monthly_by_tag(pool, user_id, ledger_id, date_pattern);
    csilk_json_t* tag_arr = csilk_json_array();
    if (tag_rows) {
        size_t     n = csilk_json_array_size(tag_rows);
        currency_t base_cur = currency_from_str("CNY");
        typedef struct {
            char    name[128];
            money_t amount;
            int64_t count;
        } tag_item_t;
        tag_item_t tags[128];
        int        tag_count = 0;
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* r = csilk_json_array_get(tag_rows, i);
            const char*         tname = csilk_json_get_string(r, "tag_name");
            const char*         cur_s = csilk_json_get_string(r, "currency");
            currency_t          cur = currency_from_str(cur_s ? cur_s : "CNY");
            money_t amt = exchange_rate_convert_m(db_get_money(r, "amount", cur), base_cur);
            int64_t cnt = db_get_int(r, "count");
            if (!tname) {
                continue;
            }
            int found = -1;
            for (int k = 0; k < tag_count; k++) {
                if (strcmp(tags[k].name, tname) == 0) {
                    found = k;
                    break;
                }
            }
            money_t acc;
            if (found >= 0) {
                if (money_add(tags[found].amount, amt, &acc) == DECIMAL_OK) {
                    tags[found].amount = acc;
                }
                tags[found].count += cnt;
            } else if (tag_count < 128) {
                strncpy(tags[tag_count].name, tname, sizeof(tags[0].name) - 1);
                tags[tag_count].name[sizeof(tags[0].name) - 1] = '\0';
                tags[tag_count].amount = amt;
                tags[tag_count].count = cnt;
                tag_count++;
            }
        }
        csilk_json_free(tag_rows);

        /* Sort tags descending by amount */
        for (int i = 0; i < tag_count - 1; i++) {
            for (int j = i + 1; j < tag_count; j++) {
                if (money_cmp(tags[j].amount, tags[i].amount) > 0) {
                    tag_item_t tmp = tags[i];
                    tags[i] = tags[j];
                    tags[j] = tmp;
                }
            }
        }
        for (int k = 0; k < tag_count; k++) {
            csilk_json_t* item = csilk_json_object();
            csilk_json_add_string(item, "tag_name", tags[k].name);
            csilk_json_add_number(item, "amount", money_to_double(tags[k].amount));
            csilk_json_add_number(item, "count", (double)tags[k].count);
            csilk_json_array_append(tag_arr, item);
        }
    }
    *out_by_tag = tag_arr;

    /* 4. Daily breakdown with currency conversion */
    csilk_json_t* daily_rows =
        mf_daily_expense_repo_monthly_daily(pool, user_id, ledger_id, date_pattern);
    csilk_json_t* daily_arr = csilk_json_array();
    if (daily_rows) {
        size_t     n = csilk_json_array_size(daily_rows);
        currency_t base_cur = currency_from_str("CNY");
        typedef struct {
            char    date[32];
            money_t income;
            money_t expense;
        } daily_item_t;
        daily_item_t daily_items[64];
        int          daily_count = 0;
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* r = csilk_json_array_get(daily_rows, i);
            const char*         dt = csilk_json_get_string(r, "expense_date");
            const char*         type = csilk_json_get_string(r, "expense_type");
            const char*         cur_s = csilk_json_get_string(r, "currency");
            currency_t          cur = currency_from_str(cur_s ? cur_s : "CNY");
            money_t amt = exchange_rate_convert_m(db_get_money(r, "amount", cur), base_cur);
            if (!dt) {
                continue;
            }
            int d_idx = -1;
            for (int d = 0; d < daily_count; d++) {
                if (strcmp(daily_items[d].date, dt) == 0) {
                    d_idx = d;
                    break;
                }
            }
            money_t acc;
            if (d_idx < 0 && daily_count < 64) {
                d_idx = daily_count++;
                strncpy(daily_items[d_idx].date, dt, sizeof(daily_items[0].date) - 1);
                daily_items[d_idx].date[sizeof(daily_items[0].date) - 1] = '\0';
                daily_items[d_idx].income = money_zero(base_cur);
                daily_items[d_idx].expense = money_zero(base_cur);
            }
            if (d_idx >= 0) {
                if (type && strcmp(type, "income") == 0) {
                    if (money_add(daily_items[d_idx].income, amt, &acc) == DECIMAL_OK) {
                        daily_items[d_idx].income = acc;
                    }
                } else {
                    if (money_add(daily_items[d_idx].expense, amt, &acc) == DECIMAL_OK) {
                        daily_items[d_idx].expense = acc;
                    }
                }
            }
        }
        csilk_json_free(daily_rows);

        for (int d = 0; d < daily_count; d++) {
            csilk_json_t* item = csilk_json_object();
            csilk_json_add_string(item, "expense_date", daily_items[d].date);
            csilk_json_add_number(item, "income", money_to_double(daily_items[d].income));
            csilk_json_add_number(item, "expense", money_to_double(daily_items[d].expense));
            csilk_json_array_append(daily_arr, item);
        }
    }
    *out_daily = daily_arr;

    out_res->code = 0;
    return 0;
}
