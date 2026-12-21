#include "application/portfolio/usecases.h"
#include "application/portfolio/internal.h"
#include "core/ledger/ledger_engine.h"
#include "domain/portfolio/repository.h"
#include "domain/portfolio/rules.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

int
portfolio_usecase_get_performance(csilk_db_pool_t*                        db_pool,
                                  const query_portfolio_cmd_t* cmd,
                                  csilk_json_t**               out_resp,
                                  portfolio_usecase_result_t*  out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!cmd || !db_pool || !out_resp) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    csilk_json_t* result =
        portfolio_repo_get_performance_transactions(db_pool, cmd->user_id, cmd->ledger_id);
    if (!result) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询失败");
        return -1;
    }

    typedef struct {
        int64_t    asset_id;
        currency_t currency;
        quantity_t total_qty;
        money_t    cost_basis;
    } asset_perf_tracker_t;

    size_t                n = csilk_json_array_size(result);
    asset_perf_tracker_t* trackers =
        (asset_perf_tracker_t*)calloc(n > 0 ? n : 1, sizeof(asset_perf_tracker_t));
    if (!trackers) {
        csilk_json_free(result);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "内存分配失败");
        return -1;
    }
    size_t tracker_count = 0;

    currency_t    base_cur = currency_from_str(cmd->base_currency ? cmd->base_currency : "CNY");
    money_t       total_gain_m = money_zero(base_cur);
    money_t       total_loss_m = money_zero(base_cur);
    money_t       total_realized_m = money_zero(base_cur);
    int           total_trades = 0;
    csilk_json_t* trades = csilk_json_array();

    for (size_t i = 0; i < n; i++) {
        csilk_json_t* row = csilk_json_array_get(result, i);
        int64_t       aid = db_get_int(row, "asset_id");
        const char*   type = csilk_json_get_string(row, "transaction_type");
        const char*   date_s = csilk_json_get_string(row, "transaction_date");
        const char*   cur_s = csilk_json_get_string(row, "currency");
        if (!cur_s || !cur_s[0]) {
            cur_s = "CNY";
        }
        currency_t cur = currency_from_str(cur_s);
        money_t    amt = db_get_money(row, "amount", cur);
        money_t    fee = db_get_money(row, "fee", cur);
        quantity_t qty = db_get_quantity(row, "quantity");
        price_t    price = db_get_price(row, "price_per_unit", cur);

        if (money_is_zero(amt) && !decimal_is_zero(price.unit_price) && !quantity_is_zero(qty)) {
            price_times_quantity(price, qty, &amt);
        }

        /* Lookup or allocate tracker for this specific asset */
        int trk_idx = -1;
        for (size_t k = 0; k < tracker_count; k++) {
            if (trackers[k].asset_id == aid) {
                trk_idx = (int)k;
                break;
            }
        }
        if (trk_idx < 0) {
            trk_idx = (int)(tracker_count++);
            trackers[trk_idx].asset_id = aid;
            trackers[trk_idx].currency = cur;
            trackers[trk_idx].total_qty = quantity_zero();
            trackers[trk_idx].cost_basis = money_zero(cur);
        }
        asset_perf_tracker_t* trk = &trackers[trk_idx];

        double  avg_cost = 0.0;
        money_t realized_m = money_zero(cur);

        if (type && strcmp(type, "buy") == 0 && quantity_is_positive(qty)) {
            total_trades++;
            money_t total_buy_cost;
            money_add(amt, fee, &total_buy_cost);
            quantity_add(trk->total_qty, qty, &trk->total_qty);
            money_add(trk->cost_basis, total_buy_cost, &trk->cost_basis);
            price_t avg_p;
            if (money_div_quantity(trk->cost_basis, trk->total_qty, 4, ROUND_HALF_UP, &avg_p) ==
                DECIMAL_OK) {
                avg_cost = price_to_double(avg_p);
            } else {
                avg_cost = price_to_double(price);
            }
            realized_m = money_zero(cur);
        } else if (type && strcmp(type, "sell") == 0 && quantity_is_positive(qty)) {
            total_trades++;
            price_t avg_p;
            if (quantity_is_positive(trk->total_qty) &&
                money_div_quantity(trk->cost_basis, trk->total_qty, 4, ROUND_HALF_UP, &avg_p) ==
                    DECIMAL_OK) {
                avg_cost = price_to_double(avg_p);
            } else {
                avg_cost = price_to_double(price);
            }

            money_t cost_reduction = money_zero(cur);
            if (quantity_is_positive(trk->total_qty)) {
                if (quantity_cmp(qty, trk->total_qty) >= 0) {
                    cost_reduction = trk->cost_basis;
                } else {
                    decimal_t ratio;
                    if (decimal_div(qty.units, trk->total_qty.units, 12, ROUND_HALF_UP, &ratio) ==
                        DECIMAL_OK) {
                        decimal_t sold_units;
                        if (decimal_mul(trk->cost_basis.amount, ratio, &sold_units) == DECIMAL_OK) {
                            decimal_round(sold_units,
                                          currency_precision(cur),
                                          ROUND_HALF_UP,
                                          &cost_reduction.amount);
                        }
                    }
                }
                money_t net_sell_proceeds;
                money_sub(amt, fee, &net_sell_proceeds);
                money_sub(net_sell_proceeds, cost_reduction, &realized_m);
                if (quantity_cmp(qty, trk->total_qty) >= 0) {
                    trk->total_qty = quantity_zero();
                    trk->cost_basis = money_zero(cur);
                } else {
                    quantity_sub(trk->total_qty, qty, &trk->total_qty);
                    money_sub(trk->cost_basis, cost_reduction, &trk->cost_basis);
                }
            } else {
                money_sub(amt, fee, &realized_m);
            }

            money_t conv_realized = realized_m;
            portfolio_internal_normalize_money_to_currency(db_pool, &conv_realized, base_cur, date_s);
            money_t acc;
            if (money_add(total_realized_m, conv_realized, &acc) == DECIMAL_OK) {
                total_realized_m = acc;
            }
            if (money_is_positive(conv_realized)) {
                if (money_add(total_gain_m, conv_realized, &acc) == DECIMAL_OK) {
                    total_gain_m = acc;
                }
            } else {
                money_t mag = money_abs(conv_realized);
                if (money_add(total_loss_m, mag, &acc) == DECIMAL_OK) {
                    total_loss_m = acc;
                }
            }
        } else if (type && (strcmp(type, "income") == 0 || strcmp(type, "dividend") == 0)) {
            total_trades++;
            realized_m = amt;
            money_t conv_realized = realized_m;
            portfolio_internal_normalize_money_to_currency(db_pool, &conv_realized, base_cur, date_s);
            money_t acc;
            if (money_add(total_realized_m, conv_realized, &acc) == DECIMAL_OK) {
                total_realized_m = acc;
            }
            if (money_is_positive(conv_realized)) {
                if (money_add(total_gain_m, conv_realized, &acc) == DECIMAL_OK) {
                    total_gain_m = acc;
                }
            } else {
                money_t mag = money_abs(conv_realized);
                if (money_add(total_loss_m, mag, &acc) == DECIMAL_OK) {
                    total_loss_m = acc;
                }
            }
            avg_cost = 0.0;
        } else if (type && strcmp(type, "fee") == 0) {
            total_trades++;
            money_t fee_amt = money_is_positive(amt) ? amt : fee;
            realized_m = money_neg(fee_amt);
            money_t conv_realized = realized_m;
            portfolio_internal_normalize_money_to_currency(db_pool, &conv_realized, base_cur, date_s);
            money_t acc;
            if (money_add(total_realized_m, conv_realized, &acc) == DECIMAL_OK) {
                total_realized_m = acc;
            }
            /* fee 折算到基准币种后恒为负数（扣减），mag = |conv| 加到 total_loss */
            money_t mag = money_abs(conv_realized);
            if (money_add(total_loss_m, mag, &acc) == DECIMAL_OK) {
                total_loss_m = acc;
            }
            avg_cost = 0.0;
        } else if (type && (strcmp(type, "split") == 0 || strcmp(type, "reverse_split") == 0)) {
            bool    is_rev = (strcmp(type, "reverse_split") == 0);
            price_t dummy_p = price;
            if (ledger_calc_split_position(trk->total_qty,
                                           trk->cost_basis,
                                           price,
                                           qty.units,
                                           is_rev,
                                           &trk->total_qty,
                                           &trk->cost_basis,
                                           &dummy_p) == 0 &&
                quantity_is_positive(trk->total_qty)) {
                price_t avg_p;
                if (money_div_quantity(trk->cost_basis, trk->total_qty, 4, ROUND_HALF_UP, &avg_p) ==
                    DECIMAL_OK) {
                    avg_cost = price_to_double(avg_p);
                }
            }
        } else if (type && strcmp(type, "stock_dividend") == 0 && quantity_is_positive(qty)) {
            if (quantity_add(trk->total_qty, qty, &trk->total_qty) == DECIMAL_OK &&
                quantity_is_positive(trk->total_qty)) {
                price_t avg_p;
                if (money_div_quantity(trk->cost_basis, trk->total_qty, 4, ROUND_HALF_UP, &avg_p) ==
                    DECIMAL_OK) {
                    avg_cost = price_to_double(avg_p);
                }
            }
        } else if (type && strcmp(type, "drip") == 0 && quantity_is_positive(qty)) {
            total_trades++;
            if (ledger_calc_drip_position(trk->total_qty,
                                          trk->cost_basis,
                                          qty,
                                          price,
                                          amt,
                                          fee,
                                          &trk->total_qty,
                                          &trk->cost_basis) == 0 &&
                quantity_is_positive(trk->total_qty)) {
                price_t avg_p;
                if (money_div_quantity(trk->cost_basis, trk->total_qty, 4, ROUND_HALF_UP, &avg_p) ==
                    DECIMAL_OK) {
                    avg_cost = price_to_double(avg_p);
                }
            }
            realized_m = money_zero(cur);
        }

        csilk_json_t* trade = csilk_json_object();
        csilk_json_add_number(trade, "id", db_get_num(row, "id"));
        csilk_json_add_string(trade, "asset_name", csilk_json_get_string(row, "asset_name"));
        csilk_json_add_string(trade, "type", type ? type : "");
        csilk_json_add_string(trade, "date", date_s ? date_s : "");
        csilk_json_add_number(trade, "quantity", mf_round_to_decimals(quantity_to_double(qty), 4));
        csilk_json_add_number(trade, "price", mf_round_to_decimals(price_to_double(price), 4));
        csilk_json_add_number(trade, "amount", mf_round_to_decimals(money_to_double(amt), 2));
        csilk_json_add_number(trade, "avg_cost_at_trade", mf_round_to_decimals(avg_cost, 4));
        csilk_json_add_number(
            trade, "realized", mf_round_to_decimals(money_to_double(realized_m), 2));
        csilk_json_add_number(trade, "fee", mf_round_to_decimals(money_to_double(fee), 2));
        csilk_json_array_append(trades, trade);
    }
    free(trackers);
    csilk_json_free(result);

    money_t cost_basis_remaining = money_zero(base_cur);
    money_t market_value_m = money_zero(base_cur);
    portfolio_usecase_get_current_holdings_totals_m(
        db_pool, cmd->user_id, cmd->ledger_id, base_cur, &cost_basis_remaining, &market_value_m);

    /* net_gain = total_gain - total_loss (money_t 精确运算) */
    money_t net_gain;
    if (money_sub(total_gain_m, total_loss_m, &net_gain) != DECIMAL_OK) {
        net_gain = total_gain_m;
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "total_trades", total_trades);
    csilk_json_add_number(
        resp, "total_gain", mf_round_to_decimals(money_to_double(total_gain_m), 2));
    csilk_json_add_number(
        resp, "total_loss", mf_round_to_decimals(money_to_double(total_loss_m), 2));
    csilk_json_add_number(resp, "net_gain", mf_round_to_decimals(money_to_double(net_gain), 2));
    csilk_json_add_number(resp,
                          "total_cost_basis_remaining",
                          mf_round_to_decimals(money_to_double(cost_basis_remaining), 2));
    csilk_json_add_number(
        resp, "total_market_value", mf_round_to_decimals(money_to_double(market_value_m), 2));
    money_t floating_pnl;
    if (money_sub(market_value_m, cost_basis_remaining, &floating_pnl) != DECIMAL_OK) {
        floating_pnl = market_value_m;
    }
    csilk_json_add_number(
        resp, "floating_pnl", mf_round_to_decimals(money_to_double(floating_pnl), 2));
    csilk_json_add_number(
        resp, "realized_pnl", mf_round_to_decimals(money_to_double(total_realized_m), 2));
    csilk_json_add_array(resp, "trades", trades);

    *out_resp = resp;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
