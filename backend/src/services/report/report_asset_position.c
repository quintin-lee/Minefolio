/**
 * @file report_asset_position.c
 * @brief 外币资产损益归因与持仓总览报表计算服务
 */

#include "services/report_asset_service.h"
#include "application/report/commands.h"
#include "application/portfolio/usecases.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include "services/market/exchange_rate_service.h"
#include "domain/portfolio/fx_table.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "core/financial/percentage.h"
#include "core/financial/money.h"
#include "core/financial/currency.h"
#include "core/financial/decimal.h"
#include "csilk/drivers/db.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void
report_fx_pnl(void* pool, const report_query_t* q, report_result_t* out_res)
{
    if (!pool || !q || !out_res) {
        if (out_res) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        }
        return;
    }
    memset(out_res, 0, sizeof(*out_res));

    const char* base_cur = (q->base_currency && q->base_currency[0]) ? q->base_currency : "CNY";

    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)q->user_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)q->ledger_id);

    const char* scope_cond =
        (q->ledger_id > 0) ? MF_LEDGER_SHARED_ACCESS_SQL("a") : "a.user_id = ?";
    char sql[2048];
    snprintf(
        sql,
        sizeof(sql),
        db_is_postgres()
            ? "SELECT a.id, a.name, a.currency, a.quantity, a.cost_basis, a.net_value, "
              "a.current_value, c.name as category_name, c.asset_type, "
              "COALESCE("
              "(SELECT rate FROM exchange_rate_history h WHERE h.base_currency = 'CNY' "
              "AND h.target_currency = a.currency "
              "AND h.rate_date <= COALESCE((SELECT to_char(MIN(t.transaction_date), 'YYYY-MM-DD') "
              "FROM transactions t WHERE t.asset_id = a.id), to_char(a.created_at, 'YYYY-MM-DD')) "
              "ORDER BY h.rate_date DESC LIMIT 1), "
              "(SELECT rate FROM exchange_rate_history h WHERE h.base_currency = 'CNY' "
              "AND h.target_currency = a.currency "
              "ORDER BY h.rate_date ASC LIMIT 1)"
              ") as initial_rate "
              "FROM assets a JOIN categories c ON a.category_id = c.id "
              "WHERE %s AND a.currency IS NOT NULL AND a.currency != ? AND a.currency != '' "
              "AND " MF_RBAC_ASSET_UNMASKED_SQL("a")
            : "SELECT a.id, a.name, a.currency, a.quantity, a.cost_basis, a.net_value, "
              "a.current_value, c.name as category_name, c.asset_type, "
              "COALESCE("
              "(SELECT rate FROM exchange_rate_history h WHERE h.base_currency = 'CNY' "
              "AND h.target_currency = a.currency "
              "AND h.rate_date <= COALESCE((SELECT date(MIN(t.transaction_date)) "
              "FROM transactions t WHERE t.asset_id = a.id), date(a.created_at)) "
              "ORDER BY h.rate_date DESC LIMIT 1), "
              "(SELECT rate FROM exchange_rate_history h WHERE h.base_currency = 'CNY' "
              "AND h.target_currency = a.currency "
              "ORDER BY h.rate_date ASC LIMIT 1)"
              ") as initial_rate "
              "FROM assets a JOIN categories c ON a.category_id = c.id "
              "WHERE %s AND a.currency IS NOT NULL AND a.currency != ? AND a.currency != '' "
              "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
        scope_cond);

    const char* params[10];
    int         pidx = 0;
    if (q->ledger_id > 0) {
        params[pidx++] = lid_str;
        params[pidx++] = uid_str;
        params[pidx++] = uid_str;
        params[pidx++] = uid_str;
    } else {
        params[pidx++] = uid_str;
    }
    params[pidx++] = base_cur;
    params[pidx++] = uid_str;
    params[pidx++] = uid_str;
    params[pidx] = NULL;

    csilk_json_t* rows = csilk_db_query_param_json((csilk_db_pool_t*)pool, sql, params);

    csilk_json_t* items = csilk_json_array();
    currency_t    base_currency = currency_from_str(base_cur);

    money_t total_foreign_cost_base = money_zero(base_currency);
    money_t total_foreign_market_base = money_zero(base_currency);
    money_t total_asset_pnl_base = money_zero(base_currency);
    money_t total_fx_pnl_base = money_zero(base_currency);
    money_t total_combined_pnl_base = money_zero(base_currency);

    if (rows) {
        size_t n = csilk_json_array_size(rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(rows, i);
            int64_t       aid = db_get_int(r, "id");
            const char*   aname = csilk_json_get_string(r, "name");
            const char*   cur = csilk_json_get_string(r, "currency");
            const char*   cname = csilk_json_get_string(r, "category_name");
            currency_t    asset_cur = currency_from_str(cur);

            quantity_t q_qty = db_get_quantity(r, "quantity");
            money_t    cost = db_get_money(r, "cost_basis", asset_cur);
            price_t    nv = db_get_price(r, "net_value", asset_cur);
            money_t    cv = db_get_money(r, "current_value", asset_cur);

            money_t current_val_orig;
            if (!money_is_zero(cv)) {
                current_val_orig = cv;
            } else if (!quantity_is_zero(q_qty) && !decimal_is_zero(nv.unit_price)) {
                price_times_quantity(nv, q_qty, &current_val_orig);
            } else {
                current_val_orig = money_zero(asset_cur);
            }

            if (money_is_zero(current_val_orig) && money_is_zero(cost)) {
                continue;
            }

            rate_t    curr_fx_r = exchange_rate_get_rate(asset_cur, base_currency);
            rate_t    cost_fx_r;
            decimal_t init_rate_d = db_get_decimal(r, "initial_rate");
            if (!decimal_is_zero(init_rate_d)) {
                cost_fx_r = rate_from_decimal(init_rate_d, asset_cur, base_currency);
            } else {
                cost_fx_r = curr_fx_r;
            }

            money_t orig_pnl;
            money_sub(current_val_orig, cost, &orig_pnl);
            money_t asset_pnl_base;
            rate_convert_money(orig_pnl, curr_fx_r, &asset_pnl_base);

            rate_t r_diff;
            r_diff.from_currency = asset_cur;
            r_diff.to_currency = base_currency;
            decimal_sub(curr_fx_r.factor, cost_fx_r.factor, &r_diff.factor);

            money_t fx_pnl_base;
            if (!money_is_zero(cost)) {
                rate_convert_money(cost, r_diff, &fx_pnl_base);
            } else {
                rate_convert_money(current_val_orig, r_diff, &fx_pnl_base);
            }

            money_t combined_pnl_base;
            money_add(asset_pnl_base, fx_pnl_base, &combined_pnl_base);

            money_t cost_in_base, val_in_base;
            rate_convert_money(cost, cost_fx_r, &cost_in_base);
            rate_convert_money(current_val_orig, curr_fx_r, &val_in_base);

            money_add(total_foreign_cost_base, cost_in_base, &total_foreign_cost_base);
            money_add(total_foreign_market_base, val_in_base, &total_foreign_market_base);
            money_add(total_asset_pnl_base, asset_pnl_base, &total_asset_pnl_base);
            money_add(total_fx_pnl_base, fx_pnl_base, &total_fx_pnl_base);
            money_add(total_combined_pnl_base, combined_pnl_base, &total_combined_pnl_base);

            csilk_json_t* it = csilk_json_object();
            csilk_json_add_number(it, "asset_id", (double)aid);
            csilk_json_add_string(it, "asset_name", aname ? aname : "");
            csilk_json_add_string(it, "currency", cur ? cur : "");
            csilk_json_add_string(it, "category_name", cname ? cname : "");
            csilk_json_add_number(it, "cost_basis_orig", money_to_double(cost));
            csilk_json_add_number(it, "current_value_orig", money_to_double(current_val_orig));
            csilk_json_add_number(it, "current_fx_rate", rate_to_double(curr_fx_r));
            csilk_json_add_number(it, "cost_fx_rate", rate_to_double(cost_fx_r));
            csilk_json_add_number(it, "asset_pnl_base", money_to_double(asset_pnl_base));
            csilk_json_add_number(it, "fx_pnl_base", money_to_double(fx_pnl_base));
            csilk_json_add_number(it, "combined_pnl_base", money_to_double(combined_pnl_base));

            percentage_t fx_pct;
            if (!decimal_is_zero(cost_fx_r.factor)) {
                decimal_t diff_pct, hundred;
                hundred = decimal_from_int(100);
                decimal_div(r_diff.factor, cost_fx_r.factor, 4, ROUND_HALF_UP, &diff_pct);
                decimal_mul(diff_pct, hundred, &diff_pct);
                fx_pct = percentage_from_decimal(diff_pct);
            } else {
                fx_pct = percentage_zero();
            }
            csilk_json_add_number(it, "fx_return_rate", percentage_to_double(fx_pct));
            csilk_json_array_append(items, it);
        }
        csilk_json_free(rows);
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_string(resp, "base_currency", base_cur);
    csilk_json_add_number(
        resp, "total_foreign_cost_base", money_to_double(total_foreign_cost_base));
    csilk_json_add_number(
        resp, "total_foreign_market_base", money_to_double(total_foreign_market_base));
    csilk_json_add_number(resp, "total_asset_pnl_base", money_to_double(total_asset_pnl_base));
    csilk_json_add_number(resp, "total_fx_pnl_base", money_to_double(total_fx_pnl_base));
    csilk_json_add_number(
        resp, "total_combined_pnl_base", money_to_double(total_combined_pnl_base));
    csilk_json_add_array(resp, "assets", items);

    out_res->code = 0;
    out_res->data_payload = resp;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
}

static decimal_t
round_cny_4(decimal_t val)
{
    decimal_t out = val;
    if (val.scale > 4) {
        if (decimal_round(val, 4, ROUND_HALF_UP, &out) != DECIMAL_OK) {
            out = val;
        }
    }
    return out;
}

void
report_position_overview(void* pool, const report_query_t* q, report_result_t* out_res)
{
    if (!pool || !q || !out_res) {
        if (out_res) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        }
        return;
    }
    memset(out_res, 0, sizeof(*out_res));

    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)q->user_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)q->ledger_id);
    char asset_sql[1536];
    snprintf(asset_sql,
             sizeof(asset_sql),
             "SELECT a.id, a.name, CAST(a.current_value AS TEXT) AS current_value, "
             "a.currency, CAST(a.cost_basis AS TEXT) AS cost_basis, "
             "c.name as category_name, c.asset_type "
             "FROM assets a JOIN categories c ON a.category_id = c.id "
             "WHERE %s AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
             (q->ledger_id > 0) ? MF_LEDGER_SHARED_ACCESS_SQL("a") : "a.user_id = ?");

    const char* params[10];
    int         pidx = 0;
    if (q->ledger_id > 0) {
        params[pidx++] = lid_str;
        params[pidx++] = uid_str;
        params[pidx++] = uid_str;
        params[pidx++] = uid_str;
    } else {
        params[pidx++] = uid_str;
    }
    params[pidx++] = uid_str;
    params[pidx++] = uid_str;
    params[pidx] = NULL;

    csilk_json_t* rows = csilk_db_query_param_json((csilk_db_pool_t*)pool, asset_sql, params);

    decimal_t total_assets_d = decimal_zero();
    decimal_t positive_assets_d = decimal_zero();
    decimal_t total_liabs_d = decimal_zero();
    decimal_t total_cost_d = decimal_zero();
    double    max_weight = 0.0;
    int64_t   max_asset_id = 0;
    char      max_asset_name[128] = "";
    double    hhi = 0.0;
    int       asset_cnt = 0;

    typedef struct {
        int64_t   id;
        char      name[128];
        decimal_t cv_d;
    } pos_item_t;

    typedef struct {
        char      name[128];
        decimal_t value_d;
    } cat_agg_t;

    cat_agg_t cats[128];
    int       cat_cnt = 0;

    if (rows) {
        size_t      n = csilk_json_array_size(rows);
        pos_item_t* pos_items = n > 0 ? (pos_item_t*)calloc(n, sizeof(pos_item_t)) : NULL;
        size_t      pos_cnt = 0;

        /* Pass 1: 累加所有非负债资产市值总计与分分类合计（128 位定点核算） */
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* r = csilk_json_array_get(rows, i);
            const char*         cur = csilk_json_get_string(r, "currency");
            decimal_t           fx = decimal_one();
            if (exchange_rate_get_to_cny_dec(cur ? cur : "CNY", &fx) != 0 ||
                !decimal_is_positive(fx)) {
                fx = decimal_one();
            }

            decimal_t cv_orig = db_get_decimal(r, "current_value");
            decimal_t cv_prod = decimal_zero();
            if (decimal_mul(cv_orig, fx, &cv_prod) != DECIMAL_OK) {
                cv_prod = decimal_zero();
            }
            decimal_t cv_d = round_cny_4(cv_prod);

            const char* atype = csilk_json_get_string(r, "asset_type");
            int         is_liab =
                (atype && (strcmp(atype, "loan") == 0 || strcmp(atype, "credit_card") == 0 ||
                           strcmp(atype, "other_liability") == 0));

            if (is_liab) {
                decimal_add(total_liabs_d, cv_d, &total_liabs_d);
            } else {
                decimal_add(total_assets_d, cv_d, &total_assets_d);
                if (decimal_is_positive(cv_d)) {
                    decimal_add(positive_assets_d, cv_d, &positive_assets_d);
                }
                asset_cnt++;

                decimal_t cb_orig = db_get_decimal(r, "cost_basis");
                decimal_t cb_prod = decimal_zero();
                if (decimal_mul(cb_orig, fx, &cb_prod) != DECIMAL_OK) {
                    cb_prod = decimal_zero();
                }
                decimal_t cb_d = round_cny_4(cb_prod);
                decimal_add(total_cost_d, cb_d, &total_cost_d);

                if (pos_items) {
                    pos_items[pos_cnt].id = db_get_int(r, "id");
                    pos_items[pos_cnt].cv_d = cv_d;
                    const char* nm = csilk_json_get_string(r, "name");
                    snprintf(pos_items[pos_cnt].name,
                             sizeof(pos_items[pos_cnt].name),
                             "%s",
                             nm ? nm : "");
                    pos_cnt++;
                }

                const char* cat_name = csilk_json_get_string(r, "category_name");
                int         found = -1;
                for (int k = 0; k < cat_cnt; k++) {
                    if (strcmp(cats[k].name, cat_name ? cat_name : "") == 0) {
                        found = k;
                        break;
                    }
                }
                if (found >= 0) {
                    decimal_add(cats[found].value_d, cv_d, &cats[found].value_d);
                } else if (cat_cnt < 128) {
                    cats[cat_cnt].value_d = cv_d;
                    snprintf(cats[cat_cnt].name,
                             sizeof(cats[cat_cnt].name),
                             "%s",
                             cat_name ? cat_name : "");
                    cat_cnt++;
                }
            }
        }

        /* Pass 2: 基于正值资产合计计算准确的持仓集中度 HHI 与最大单仓权重，避免负余额压低分母 */
        double positive_assets_f = decimal_to_double(positive_assets_d);
        if (positive_assets_f > 0.0 && pos_items) {
            for (size_t i = 0; i < pos_cnt; i++) {
                double cv_f = decimal_to_double(pos_items[i].cv_d);
                if (cv_f > 0.0) {
                    double w = cv_f / positive_assets_f;
                    hhi += w * w;
                    if (w > max_weight) {
                        max_weight = w;
                        max_asset_id = pos_items[i].id;
                        snprintf(max_asset_name, sizeof(max_asset_name), "%s", pos_items[i].name);
                    }
                }
            }
        }
        free(pos_items);
        csilk_json_free(rows);
    }

    decimal_t net_worth_d = decimal_zero();
    decimal_t total_pnl_d = decimal_zero();
    decimal_sub(total_assets_d, total_liabs_d, &net_worth_d);
    decimal_sub(total_assets_d, total_cost_d, &total_pnl_d);

    double total_return_pct = 0.0;
    if (decimal_is_positive(total_cost_d)) {
        decimal_t pnl_100 = decimal_zero();
        decimal_t ret_d = decimal_zero();
        if (decimal_mul(total_pnl_d, decimal_from_int(100), &pnl_100) == DECIMAL_OK &&
            decimal_div(pnl_100, total_cost_d, 4, ROUND_HALF_UP, &ret_d) == DECIMAL_OK) {
            total_return_pct = decimal_to_double(ret_d);
        }
    }

    double total_assets = decimal_to_double(total_assets_d);
    double total_liabs = decimal_to_double(total_liabs_d);
    double total_cost = decimal_to_double(total_cost_d);
    double net_worth = decimal_to_double(net_worth_d);
    double total_pnl = decimal_to_double(total_pnl_d);

    double daily_pnl = 0.0;
    double daily_pnl_pct = 0.0;
    char   daily_pnl_date[16] = "";
    int    updated_today_count = 0;
    int    estimated_today_count = 0;
    int    active_holding_count = 0;
    {
        query_portfolio_cmd_t pcmd = {
            .user_id = q->user_id,
            .ledger_id = q->ledger_id,
            .base_currency = "CNY",
        };
        csilk_json_t*              h_resp = NULL;
        portfolio_usecase_result_t h_res = {0};
        if (portfolio_usecase_get_holdings(pool, &pcmd, &h_resp, &h_res) == 0 && h_resp) {
            const csilk_json_t* sum_obj = csilk_json_get(h_resp, "summary");
            if (sum_obj) {
                daily_pnl = db_get_num(sum_obj, "total_daily_pnl");
                daily_pnl_pct = db_get_num(sum_obj, "daily_pnl_pct");
                updated_today_count = (int)db_get_int(sum_obj, "updated_today_count");
                estimated_today_count = (int)db_get_int(sum_obj, "estimated_today_count");
                active_holding_count = (int)db_get_int(sum_obj, "active_holding_count");
                const char* lnd = csilk_json_get_string(sum_obj, "latest_nav_date");
                if (lnd && lnd[0]) {
                    snprintf(daily_pnl_date, sizeof(daily_pnl_date), "%.*s", 10, lnd);
                }
            }
            csilk_json_free(h_resp);
        }
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "total_assets", total_assets);
    csilk_json_add_number(resp, "total_liabilities", total_liabs);
    csilk_json_add_number(resp, "net_worth", net_worth);
    csilk_json_add_number(resp, "total_cost", total_cost);
    csilk_json_add_number(resp, "total_pnl", total_pnl);
    csilk_json_add_number(resp, "total_return_pct", total_return_pct);
    csilk_json_add_number(resp, "daily_pnl", daily_pnl);
    csilk_json_add_number(resp, "daily_pnl_pct", daily_pnl_pct);
    csilk_json_add_string(resp, "daily_pnl_date", daily_pnl_date);
    csilk_json_add_number(resp, "updated_today_count", (double)updated_today_count);
    csilk_json_add_number(resp, "estimated_today_count", (double)estimated_today_count);
    csilk_json_add_number(resp, "active_holding_count", (double)active_holding_count);
    csilk_json_add_number(resp, "hhi", hhi);
    csilk_json_add_number(resp, "max_holding_weight", max_weight);
    csilk_json_add_number(resp, "max_holding_asset_id", (double)max_asset_id);
    csilk_json_add_string(resp, "max_holding_name", max_asset_name);
    csilk_json_add_number(resp, "asset_count", (double)asset_cnt);

    decimal_t positive_cat_total_d = decimal_zero();
    for (int k = 0; k < cat_cnt; k++) {
        if (decimal_is_positive(cats[k].value_d)) {
            decimal_add(positive_cat_total_d, cats[k].value_d, &positive_cat_total_d);
        }
    }

    csilk_json_t* cat_arr = csilk_json_array();
    for (int k = 0; k < cat_cnt; k++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "name", cats[k].name);
        csilk_json_add_number(item, "value", decimal_to_double(cats[k].value_d));
        double cat_pct = 0.0;
        if (decimal_is_positive(cats[k].value_d) && decimal_is_positive(positive_cat_total_d)) {
            decimal_t v100 = decimal_zero();
            decimal_t pct_d = decimal_zero();
            if (decimal_mul(cats[k].value_d, decimal_from_int(100), &v100) == DECIMAL_OK &&
                decimal_div(v100, positive_cat_total_d, 4, ROUND_HALF_UP, &pct_d) == DECIMAL_OK) {
                cat_pct = decimal_to_double(pct_d);
            }
        }
        csilk_json_add_number(item, "pct", cat_pct);
        csilk_json_array_append(cat_arr, item);
    }
    csilk_json_add_array(resp, "by_category", cat_arr);

    out_res->code = 0;
    out_res->data_payload = resp;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
}
