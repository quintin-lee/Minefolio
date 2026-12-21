#include "application/asset/usecases.h"
#include "application/portfolio/usecases.h"
#include "domain/asset/entity.h"
#include "domain/asset/rules.h"
#include "domain/asset/performance.h"
#include "domain/portfolio/rules.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "common/balance.h"
#include "common/db.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "core/ledger/ledger_engine.h"
#include "application/account/usecases.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "common/ledger_utils.h"
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
asset_usecase_get(
    csilk_db_pool_t* pool, int64_t user_id, int64_t caller_user_id, int64_t id, csilk_json_t** out_json)
{
    if (!out_json) {
        return -1;
    }
    *out_json = NULL;

    csilk_db_pool_t* db_pool = pool;
    csilk_json_t*    result = asset_get(db_pool, user_id, caller_user_id, id);
    if (!result || csilk_json_array_size(result) == 0) {
        if (result) {
            csilk_json_free(result);
        }
        return 1003;
    }

    const csilk_json_t* row = csilk_json_array_get(result, 0);
    bool                mask_bal = csilk_json_get_bool(row, "is_balance_masked");
    bool                mask_acc = csilk_json_get_bool(row, "is_account_no_masked");
    csilk_json_t*       resp = csilk_json_object();
    csilk_json_add_number(resp, "id", db_get_num(row, "id"));
    csilk_json_add_number(resp, "ledger_id", db_get_num(row, "ledger_id"));
    csilk_json_add_number(resp, "category_id", db_get_num(row, "category_id"));
    csilk_json_add_string(resp, "name", csilk_json_get_string(row, "name"));
    csilk_json_add_string(resp, "account_no", csilk_json_get_string(row, "account_no"));
    csilk_json_add_bool(resp, "is_account_no_masked", mask_acc);
    csilk_json_add_number(resp, "current_value", db_get_num(row, "current_value"));
    csilk_json_add_bool(resp, "is_balance_masked", mask_bal);
    csilk_json_add_string(resp, "currency", csilk_json_get_string(row, "currency"));
    csilk_json_add_string(resp, "note", csilk_json_get_string(row, "note"));
    csilk_json_add_string(resp, "category_name", csilk_json_get_string(row, "category_name"));
    csilk_json_add_number(resp, "account_id", db_get_num(row, "account_id"));
    csilk_json_add_string(resp, "account_name", csilk_json_get_string(row, "account_name"));
    csilk_json_add_string(resp, "institution", csilk_json_get_string(row, "institution"));
    csilk_json_add_string(resp, "asset_type", csilk_json_get_string(row, "asset_type"));
    csilk_json_add_number(resp, "quantity", db_get_num(row, "quantity"));
    csilk_json_add_number(resp, "cost_basis", db_get_num(row, "cost_basis"));
    csilk_json_add_number(resp, "net_value", db_get_num(row, "net_value"));
    csilk_json_add_string(resp, "created_at", csilk_json_get_string(row, "created_at"));
    csilk_json_add_string(resp, "updated_at", csilk_json_get_string(row, "updated_at"));

    csilk_json_t* tx_rows = asset_transactions(db_pool, user_id, caller_user_id, id);
    csilk_json_t* transactions = csilk_json_array();
    if (tx_rows) {
        size_t n = csilk_json_array_size(tx_rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* tr = csilk_json_array_get(tx_rows, i);
            csilk_json_t* item = csilk_json_object();
            csilk_json_add_number(item, "id", db_get_num(tr, "id"));
            csilk_json_add_number(item, "asset_id", db_get_num(tr, "asset_id"));
            csilk_json_add_string(
                item, "transaction_type", csilk_json_get_string(tr, "transaction_type"));
            if (mask_bal) {
                csilk_json_add_number(item, "amount", 0.0);
                csilk_json_add_number(item, "quantity", 0.0);
                csilk_json_add_number(item, "price_per_unit", 0.0);
                csilk_json_add_bool(item, "is_balance_masked", true);
            } else {
                csilk_json_add_number(item, "amount", db_get_num(tr, "amount"));
                csilk_json_add_number(item, "quantity", db_get_num(tr, "quantity"));
                csilk_json_add_number(item, "price_per_unit", db_get_num(tr, "price_per_unit"));
                csilk_json_add_bool(item, "is_balance_masked", false);
            }
            csilk_json_add_string(item, "currency", csilk_json_get_string(tr, "currency"));
            csilk_json_add_string(
                item, "transaction_date", csilk_json_get_string(tr, "transaction_date"));
            csilk_json_add_string(item, "note", csilk_json_get_string(tr, "note"));
            csilk_json_add_string(item, "created_at", csilk_json_get_string(tr, "created_at"));
            csilk_json_array_append(transactions, item);
        }
        csilk_json_free(tx_rows);
    }
    csilk_json_add_array(resp, "transactions", transactions);

    /* ── 扩展：区间收益 + 当日涨跌 + 组合权重 ─────────────────── */

    /* 1. 区间收益（1M/3M/6M/1Y/ALL）：从价格历史序列计算 */
    int64_t aid64 = db_get_int(row, "id");
    /* 取过去 365 天的价格序列 */
    char today_str[16], year_ago_str[16];
    {
        time_t    now_t = time(NULL);
        struct tm tm_now;
        localtime_r(&now_t, &tm_now);
        strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);
        time_t    year_ago = now_t - 365 * 86400;
        struct tm tm_y;
        localtime_r(&year_ago, &tm_y);
        strftime(year_ago_str, sizeof(year_ago_str), "%Y-%m-%d", &tm_y);
    }
    csilk_json_t* price_rows =
        mf_market_repo_price_history_range(db_pool, user_id, aid64, year_ago_str, today_str);
    if (price_rows && csilk_json_array_size(price_rows) >= 1) {
        size_t            pn = csilk_json_array_size(price_rows);
        mf_price_point_t* series = (mf_price_point_t*)calloc(pn, sizeof(mf_price_point_t));
        if (series) {
            for (size_t i = 0; i < pn; i++) {
                const csilk_json_t* pr = csilk_json_array_get(price_rows, i);
                const char*         pd = csilk_json_get_string(pr, "price_date");
                const char*         cur = csilk_json_get_string(pr, "currency");
                currency_t          c = cur ? currency_from_str(cur) : currency_from_str("CNY");
                if (pd) {
                    snprintf(series[i].date, sizeof(series[i].date), "%s", pd);
                }
                series[i].price = db_get_price(pr, "price", c);
            }
            if (pn >= 2) {
                mf_interval_returns_t rets;
                memset(&rets, 0, sizeof(rets));
                if (mf_interval_returns_from_series(series, pn, today_str, &rets) == 0) {
                    csilk_json_t* ret_obj = csilk_json_object();
                    csilk_json_add_number(ret_obj, "ret_1m", rets.ret_1m);
                    csilk_json_add_bool(ret_obj, "valid_1m", rets.valid_1m ? 1 : 0);
                    csilk_json_add_number(ret_obj, "ret_3m", rets.ret_3m);
                    csilk_json_add_bool(ret_obj, "valid_3m", rets.valid_3m ? 1 : 0);
                    csilk_json_add_number(ret_obj, "ret_6m", rets.ret_6m);
                    csilk_json_add_bool(ret_obj, "valid_6m", rets.valid_6m ? 1 : 0);
                    csilk_json_add_number(ret_obj, "ret_1y", rets.ret_1y);
                    csilk_json_add_bool(ret_obj, "valid_1y", rets.valid_1y ? 1 : 0);
                    csilk_json_add_number(ret_obj, "ret_all", rets.ret_all);
                    csilk_json_add_bool(ret_obj, "valid_all", rets.valid_all ? 1 : 0);
                    csilk_json_add_object(resp, "interval_returns", ret_obj);
                } else {
                    csilk_json_add_object(resp, "interval_returns", NULL);
                }
            }

            /* 2. 当日涨跌与当日盈亏（基于最新净值与上一净值日净值） */
            if (!mask_bal) {
                const csilk_json_t* last_pr = csilk_json_array_get(price_rows, pn - 1);
                const char*         last_cur_s = csilk_json_get_string(last_pr, "currency");
                currency_t          last_cur = currency_from_str(last_cur_s ? last_cur_s : "CNY");
                bool                last_est = db_get_int(last_pr, "is_estimated") != 0;
                const char*         last_date = csilk_json_get_string(last_pr, "price_date");

                price_t prev_nv = db_get_price(last_pr, "prev_price", last_cur);
                if (!decimal_is_positive(prev_nv.unit_price) && pn >= 2) {
                    prev_nv = series[pn - 2].price;
                }

                if (last_date && last_date[0]) {
                    csilk_json_add_string(resp, "nav_date", last_date);
                }
                csilk_json_add_bool(resp, "is_estimated", last_est);

                if (decimal_is_positive(prev_nv.unit_price)) {
                    csilk_json_add_number(resp, "prev_net_value", price_to_double(prev_nv));

                    mf_price_point_t pair_pts[2];
                    memset(pair_pts, 0, sizeof(pair_pts));
                    pair_pts[0].price = prev_nv;
                    pair_pts[1] = series[pn - 1];

                    money_t daily_change;
                    double  daily_pct = 0.0;
                    if (mf_daily_change_from_series(pair_pts, 2, &daily_change, &daily_pct) == 0) {
                        csilk_json_t* daily_obj = csilk_json_object();
                        char          chg_str[64];
                        money_to_string(daily_change, chg_str, sizeof(chg_str));
                        csilk_json_add_string(daily_obj, "change", chg_str);
                        csilk_json_add_number(daily_obj, "pct", daily_pct);
                        csilk_json_add_object(resp, "daily_change", daily_obj);
                    }

                    quantity_t cur_qty_q = db_get_quantity(row, "quantity");
                    price_t    cur_nv_p = db_get_price(row, "net_value", last_cur);
                    if (!quantity_is_negative(cur_qty_q) && last_date && last_date[0]) {
                        mf_holding_item_t hit = {0};
                        hit.asset_id = aid64;
                        hit.currency = last_cur;
                        hit.quantity = cur_qty_q;
                        bool is_stale_nav = (strcmp(last_date, today_str) < 0);
                        if (is_stale_nav && decimal_is_positive(series[pn - 1].price.unit_price)) {
                            hit.net_value = series[pn - 1].price;
                        } else {
                            hit.net_value = decimal_is_positive(cur_nv_p.unit_price)
                                                ? cur_nv_p
                                                : series[pn - 1].price;
                        }
                        hit.prev_net_value = prev_nv;
                        snprintf(hit.nav_date, sizeof(hit.nav_date), "%.*s", 10, last_date);
                        hit.is_estimated = last_est;

                        if (portfolio_usecase_compute_asset_daily_pnl(
                                db_pool, user_id, &hit, today_str) == 0 &&
                            hit.has_daily_pnl) {
                            csilk_json_add_number(
                                resp,
                                "daily_pnl",
                                mf_round_to_decimals(money_to_double(hit.daily_pnl), 2));
                            csilk_json_add_number(
                                resp, "daily_pnl_pct", mf_round_to_decimals(hit.daily_pnl_pct, 2));
                            csilk_json_add_bool(resp, "is_opening_day", hit.is_opening_day);
                        }
                    }
                }
            }

            free(series);
        }
    }
    if (price_rows) {
        csilk_json_free(price_rows);
    }

    /* 3. 组合权重（占该资产所属账本全部非负债资产市值比例，按本位币折算） */
    if (mask_bal) {
        csilk_json_add_number(resp, "portfolio_weight", 0.0);
    } else {
        int64_t ledger_id = db_get_int(row, "ledger_id");
        if (ledger_id <= 0) {
            ledger_id = ledger_get_default(db_pool, user_id);
        }
        currency_t  base_cur = currency_from_str("CNY");
        const char* self_cur_str = csilk_json_get_string(row, "currency");
        currency_t  self_cur = currency_from_str(self_cur_str ? self_cur_str : "CNY");
        money_t     self_val_m = db_get_money(row, "current_value", self_cur);
        money_t     self_base = exchange_rate_convert_m(self_val_m, base_cur);

        csilk_json_t* all_rows = asset_list_values_with_type(db_pool, user_id, ledger_id);

        money_t total_mkt_base = money_zero(base_cur);
        if (all_rows) {
            size_t tn = csilk_json_array_size(all_rows);
            for (size_t i = 0; i < tn; i++) {
                const csilk_json_t* item = csilk_json_array_get(all_rows, i);
                const char*         cur_s = csilk_json_get_string(item, "currency");
                currency_t          item_cur = currency_from_str(cur_s ? cur_s : "CNY");
                money_t             item_val = db_get_money(item, "current_value", item_cur);
                money_t             item_base = exchange_rate_convert_m(item_val, base_cur);
                if (!money_is_positive(item_base)) {
                    continue;
                }
                money_t             sum;
                if (money_add(total_mkt_base, item_base, &sum) == DECIMAL_OK) {
                    total_mkt_base = sum;
                }
            }
            csilk_json_free(all_rows);
        }

        double weight = 0.0;
        if (!money_is_zero(total_mkt_base) && !money_is_negative(total_mkt_base) &&
            !money_is_zero(self_base) && !money_is_negative(self_base)) {
            decimal_t w_dec;
            if (decimal_div(self_base.amount, total_mkt_base.amount, 6, ROUND_HALF_UP, &w_dec) ==
                DECIMAL_OK) {
                weight = decimal_to_double(w_dec);
            }
        }
        csilk_json_add_number(resp, "portfolio_weight", weight);
    }

    csilk_json_free(result);

    *out_json = resp;
    return 0;
}

int
asset_usecase_query(csilk_db_pool_t*                       pool,
                    const query_asset_filter_t* filter,
                    csilk_json_t**              out_list,
                    int64_t*                    out_total)
{
    if (!out_list || !out_total || !filter) {
        return -1;
    }
    *out_list = asset_list_since(pool,
                                 filter->user_id,
                                 filter->caller_user_id,
                                 filter->ledger_id,
                                 filter->page,
                                 filter->page_size,
                                 filter->category_id,
                                 filter->account_id,
                                 filter->updated_since,
                                 out_total);
    return (*out_list != NULL) ? 0 : -1;
}

int
asset_usecase_query_logs(csilk_db_pool_t*                           pool,
                         const query_asset_log_filter_t* filter,
                         csilk_json_t**                  out_list,
                         int64_t*                        out_total)
{
    if (!out_list || !out_total || !filter) {
        return -1;
    }
    *out_list = asset_balance_logs_list_for_ledger(pool,
                                                   filter->user_id,
                                                   filter->caller_user_id,
                                                   filter->ledger_id,
                                                   filter->page,
                                                   filter->page_size,
                                                   filter->asset_id,
                                                   out_total);
    return (*out_list != NULL) ? 0 : -1;
}

int
asset_usecase_get_in_ledger(csilk_db_pool_t*           pool,
                            int64_t         user_id,
                            int64_t         caller_user_id,
                            int64_t         ledger_id,
                            int64_t         id,
                            csilk_json_t**  out_json)
{
    int rc = asset_usecase_get(pool, user_id, caller_user_id, id, out_json);
    if (rc != 0 || !out_json || !*out_json) {
        return rc;
    }
    if (ledger_id > 0 && db_get_int(*out_json, "ledger_id") != ledger_id) {
        csilk_json_free(*out_json);
        *out_json = NULL;
        return 1003;
    }
    return 0;
}

int
asset_usecase_validate_rebuild_single_in_ledger(csilk_db_pool_t*                   pool,
                                                int64_t                 user_id,
                                                int64_t                 ledger_id,
                                                int64_t                 id,
                                                asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    csilk_json_t* cur = asset_get_raw(pool, user_id, id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        return -1;
    }
    const csilk_json_t* row = csilk_json_array_get(cur, 0);
    int64_t             asset_lid = db_get_int(row, "ledger_id");
    int64_t             asset_acct_id = db_get_int(row, "account_id");
    csilk_json_free(cur);

    if (ledger_id > 0 && asset_lid != ledger_id) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不属于当前账本");
        return -1;
    }
    if (account_usecase_check_permission(
            pool, asset_lid, user_id, asset_acct_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无操作权限");
        return -1;
    }
    return 0;
}

int
asset_usecase_validate_rebuild_single(csilk_db_pool_t*                   pool,
                                      int64_t                 user_id,
                                      int64_t                 id,
                                      asset_usecase_result_t* out_res)
{
    return asset_usecase_validate_rebuild_single_in_ledger(pool, user_id, 0, id, out_res);
}

int
asset_usecase_rebuild_single_in_ledger(csilk_db_pool_t*                   pool,
                                       int64_t                 user_id,
                                       int64_t                 ledger_id,
                                       int64_t                 id,
                                       csilk_json_t**          out_data,
                                       asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    csilk_db_pool_t* db_pool = pool;
    csilk_json_t*    cur = asset_get_raw(db_pool, user_id, id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        return -1;
    }

    const csilk_json_t* row = csilk_json_array_get(cur, 0);
    int64_t             asset_lid = db_get_int(row, "ledger_id");
    int64_t             asset_acct_id = db_get_int(row, "account_id");
    const char*         asset_type = csilk_json_get_string(row, "asset_type");
    int                 is_investment = mf_asset_is_investment_type_str(asset_type);
    csilk_json_free(cur);

    if (ledger_id > 0 && asset_lid != ledger_id) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不属于当前账本");
        return -1;
    }
    if (account_usecase_check_permission(
            pool, asset_lid, user_id, asset_acct_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
        out_res->code = 1004;
        snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 关联账户无操作权限");
        return -1;
    }

    int mask_bal = 0, mask_acc = 0;
    if (asset_acct_id > 0) {
        account_perm_get_effective_masks(
            db_pool, asset_lid, asset_acct_id, user_id, &mask_bal, &mask_acc);
    }

    csilk_json_t* data = csilk_json_object();

    if (is_investment) {
        ledger_position_state_t pos_state = {0};
        if (ledger_rebuild_position(db_pool, user_id, id, &pos_state) != 0) {
            csilk_json_free(data);
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "持仓重建失败");
            return -1;
        }
        csilk_json_add_number(data, "asset_id", (double)id);
        if (mask_bal) {
            csilk_json_add_string(data, "quantity", "0");
            csilk_json_add_string(data, "cost_basis", "0.00");
            csilk_json_add_string(data, "net_value", "0.00");
            csilk_json_add_string(data, "current_value", "0.00");
            csilk_json_add_string(data, "realized_pnl", "0.00");
            csilk_json_add_string(data, "unrealized_pnl", "0.00");
            csilk_json_add_bool(data, "is_balance_masked", true);
        } else {
            char q_buf[64], c_buf[64], nv_buf[64], cv_buf[64], rp_buf[64], up_buf[64];
            quantity_to_string(pos_state.quantity, q_buf, sizeof(q_buf));
            money_to_string(pos_state.cost_basis, c_buf, sizeof(c_buf));
            price_to_string(pos_state.net_value, nv_buf, sizeof(nv_buf));
            money_to_string(pos_state.current_value, cv_buf, sizeof(cv_buf));
            money_to_string(pos_state.realized_pnl, rp_buf, sizeof(rp_buf));
            money_to_string(pos_state.unrealized_pnl, up_buf, sizeof(up_buf));

            csilk_json_add_string(data, "quantity", q_buf);
            csilk_json_add_string(data, "cost_basis", c_buf);
            csilk_json_add_string(data, "net_value", nv_buf);
            csilk_json_add_string(data, "current_value", cv_buf);
            csilk_json_add_string(data, "realized_pnl", rp_buf);
            csilk_json_add_string(data, "unrealized_pnl", up_buf);
            csilk_json_add_bool(data, "is_balance_masked", false);
        }
    } else {
        ledger_account_state_t acc_state = {0};
        if (ledger_rebuild_account(db_pool, user_id, id, &acc_state) != 0) {
            csilk_json_free(data);
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "账户余额重建失败");
            return -1;
        }
        csilk_json_add_number(data, "asset_id", (double)id);
        if (mask_bal) {
            csilk_json_add_string(data, "balance", "0.00");
            csilk_json_add_bool(data, "is_balance_masked", true);
        } else {
            char bal_buf[64];
            money_to_string(acc_state.balance, bal_buf, sizeof(bal_buf));
            csilk_json_add_string(data, "balance", bal_buf);
            csilk_json_add_bool(data, "is_balance_masked", false);
        }
        csilk_json_add_number(data, "tx_count", (double)acc_state.tx_count);
    }

    if (out_data) {
        *out_data = data;
    } else {
        csilk_json_free(data);
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
asset_usecase_rebuild_single(csilk_db_pool_t*                   pool,
                             int64_t                 user_id,
                             int64_t                 id,
                             csilk_json_t**          out_data,
                             asset_usecase_result_t* out_res)
{
    return asset_usecase_rebuild_single_in_ledger(pool, user_id, 0, id, out_data, out_res);
}

int
asset_usecase_rebuild_all_in_ledger(csilk_db_pool_t*                   pool,
                                    int64_t                 user_id,
                                    int64_t                 ledger_id,
                                    asset_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));

    csilk_db_pool_t* db_pool = pool;
    if (ledger_id > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(db_pool, ledger_id, user_id, role, sizeof(role)) ||
            (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "Forbidden: 无当前账本写入权限");
            return -1;
        }
    }
    if (ledger_rebuild_portfolio_in_ledger(db_pool, user_id, ledger_id) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "组合账本重建失败");
        return -1;
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
asset_usecase_rebuild_all(csilk_db_pool_t* pool, int64_t user_id, asset_usecase_result_t* out_res)
{
    return asset_usecase_rebuild_all_in_ledger(pool, user_id, 0, out_res);
}
