#include "application/portfolio/usecases.h"
#include "application/portfolio/internal.h"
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

static int
persist_daily_pnl_row(csilk_db_pool_t*                               pool,
                      int64_t                             user_id,
                      int64_t                             ledger_id,
                      int64_t                             asset_id,
                      currency_t                          asset_cur,
                      const mf_portfolio_daily_pnl_row_t* row)
{
    char    fx_str[64] = "1.000000";
    money_t daily_pnl_cny_m = money_from_decimal(row->daily_pnl.amount, CURRENCY_CNY);
    if (!currency_equals(asset_cur, CURRENCY_CNY)) {
        decimal_t fx_dec = decimal_one();
        if (exchange_rate_get_historical_or_latest_dec(
                pool, asset_cur, row->pnl_date, &fx_dec) == 0 &&
            decimal_is_positive(fx_dec)) {
            rate_t r = rate_from_decimal(fx_dec, asset_cur, CURRENCY_CNY);
            rate_to_string_fixed(r, 6, fx_str, sizeof(fx_str));
            money_t cny_m;
            if (rate_convert_money(row->daily_pnl, r, &cny_m) == DECIMAL_OK) {
                daily_pnl_cny_m = cny_m;
            }
        }
    }

    char         qty_str[64], prev_nv_str[64], nv_str[64];
    char         prev_mv_str[64], mv_str[64], pnl_str[64], pct_str[64], pnl_cny_str[64];
    percentage_t eff_pct = row->daily_pnl_pct_dec;
    if (decimal_is_zero(eff_pct.percent) && row->daily_pnl_pct != 0.0) {
        percentage_from_double(row->daily_pnl_pct, 4, &eff_pct);
    }

    quantity_to_string_fixed(row->quantity, 8, qty_str, sizeof(qty_str));
    price_to_string_fixed(row->prev_net_value, 8, prev_nv_str, sizeof(prev_nv_str));
    price_to_string_fixed(row->net_value, 8, nv_str, sizeof(nv_str));
    money_to_string(row->prev_market_value, prev_mv_str, sizeof(prev_mv_str));
    money_to_string(row->market_value, mv_str, sizeof(mv_str));
    money_to_string(row->daily_pnl, pnl_str, sizeof(pnl_str));
    percentage_to_string_fixed(eff_pct, 4, pct_str, sizeof(pct_str));
    money_to_string(daily_pnl_cny_m, pnl_cny_str, sizeof(pnl_cny_str));

    return portfolio_repo_upsert_daily_pnl(pool,
                                           user_id,
                                           ledger_id,
                                           asset_id,
                                           row->pnl_date,
                                           qty_str,
                                           prev_nv_str,
                                           nv_str,
                                           prev_mv_str,
                                           mv_str,
                                           pnl_str,
                                           pct_str,
                                           currency_code(&asset_cur),
                                           fx_str,
                                           pnl_cny_str,
                                           row->is_estimated,
                                           row->is_opening_day);
}

int
portfolio_usecase_compute_asset_daily_pnl(csilk_db_pool_t*              pool,
                                          int64_t            user_id,
                                          mf_holding_item_t* io_item,
                                          const char*        today_date)
{
    if (!pool || user_id <= 0 || !io_item || io_item->asset_id <= 0 || !io_item->nav_date[0]) {
        return -1;
    }

    const char*   ref_date = (today_date && today_date[0]) ? today_date : io_item->nav_date;
    bool          need_post_nav = (strcmp(io_item->nav_date, ref_date) < 0);
    csilk_json_t* day_rows =
        need_post_nav ? portfolio_repo_get_asset_all_trades(pool, user_id, io_item->asset_id)
                      : portfolio_repo_get_asset_day_trades(
                            pool, user_id, io_item->asset_id, io_item->nav_date);
    size_t                      day_cnt = day_rows ? csilk_json_array_size(day_rows) : 0;
    mf_portfolio_trade_event_t* day_events =
        day_cnt > 0
            ? (mf_portfolio_trade_event_t*)calloc(day_cnt, sizeof(mf_portfolio_trade_event_t))
            : NULL;
    if (day_rows && day_cnt > 0 && day_events) {
        for (size_t i = 0; i < day_cnt; i++) {
            const csilk_json_t* r = csilk_json_array_get(day_rows, i);
            day_events[i].asset_id = io_item->asset_id;
            const char* tp = csilk_json_get_string(r, "transaction_type");
            if (tp) {
                snprintf(day_events[i].type, sizeof(day_events[i].type), "%s", tp);
            }
            const char* td = csilk_json_get_string(r, "transaction_date");
            if (td && td[0]) {
                snprintf(day_events[i].tx_date, sizeof(day_events[i].tx_date), "%.*s", 10, td);
            }
            const char* cur_s = csilk_json_get_string(r, "currency");
            currency_t  ev_cur = (cur_s && cur_s[0]) ? currency_from_str(cur_s) : io_item->currency;
            day_events[i].quantity = db_get_quantity(r, "quantity");
            day_events[i].amount = db_get_money(r, "amount", ev_cur);
            day_events[i].price = db_get_price(r, "price_per_unit", ev_cur);
            day_events[i].fee = db_get_money(r, "fee", ev_cur);
            day_events[i].is_opening = (db_get_int(r, "is_opening") != 0);
            portfolio_internal_normalize_trade_event_currency(pool, &day_events[i], io_item->currency);
        }
    }
    if (day_rows) {
        csilk_json_free(day_rows);
    }

    int rc = mf_portfolio_rule_calc_daily_pnl(io_item, 1, day_events, day_cnt, ref_date);
    free(day_events);
    return rc;
}

int
portfolio_usecase_record_asset_daily_pnl(csilk_db_pool_t*       pool,
                                         int64_t     user_id,
                                         int64_t     ledger_id,
                                         int64_t     asset_id,
                                         const char* nav_date,
                                         quantity_t  qty,
                                         price_t     prev_nav,
                                         price_t     curr_nav,
                                         currency_t  asset_cur,
                                         bool        is_estimated)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !nav_date || !nav_date[0]) {
        return -1;
    }
    if (!decimal_is_positive(prev_nav.unit_price) || !decimal_is_positive(curr_nav.unit_price)) {
        return 0;
    }

    mf_holding_item_t item = {0};
    item.asset_id = asset_id;
    item.currency = asset_cur;
    item.quantity = qty;
    item.net_value = curr_nav;
    item.prev_net_value = prev_nav;
    item.is_estimated = is_estimated;
    snprintf(item.nav_date, sizeof(item.nav_date), "%.*s", 10, nav_date);

    if (portfolio_usecase_compute_asset_daily_pnl(pool, user_id, &item, nav_date) != 0 ||
        !item.has_daily_pnl) {
        return 0;
    }

    mf_portfolio_daily_pnl_row_t row = {0};
    snprintf(row.pnl_date, sizeof(row.pnl_date), "%.*s", 10, item.nav_date);
    row.quantity = qty;
    row.prev_net_value = prev_nav;
    row.net_value = curr_nav;
    row.prev_market_value = item.prev_market_value;
    row.market_value = item.market_value;
    row.daily_pnl = item.daily_pnl;
    row.daily_pnl_pct = item.daily_pnl_pct;
    row.daily_pnl_pct_dec = item.daily_pnl_pct_dec;
    row.is_estimated = is_estimated;
    row.is_opening_day = item.is_opening_day;

    return persist_daily_pnl_row(pool, user_id, ledger_id, asset_id, asset_cur, &row);
}

int
portfolio_usecase_rebuild_asset_daily_pnl(
    csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, const char* from_date, int* out_days_written)
{
    if (out_days_written) {
        *out_days_written = 0;
    }
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }

    csilk_json_t* asset_rows = asset_get_raw(pool, user_id, asset_id);
    if (!asset_rows || csilk_json_array_size(asset_rows) == 0) {
        if (asset_rows) {
            csilk_json_free(asset_rows);
        }
        return -1;
    }
    const csilk_json_t* asset_row = csilk_json_array_get(asset_rows, 0);
    int64_t             asset_owner_id = db_get_int(asset_row, "user_id");
    if (asset_owner_id <= 0) {
        asset_owner_id = user_id;
    }
    int64_t             ledger_id = db_get_int(asset_row, "ledger_id");
    const char*         cur_s = csilk_json_get_string(asset_row, "currency");
    currency_t          asset_cur = currency_from_str((cur_s && cur_s[0]) ? cur_s : "CNY");
    quantity_t          curr_asset_qty = db_get_quantity(asset_row, "quantity");
    csilk_json_free(asset_rows);

    csilk_json_t* trade_rows = portfolio_repo_get_asset_all_trades_by_asset(pool, asset_id);
    csilk_json_t* price_rows = portfolio_repo_get_asset_price_series(pool, asset_id);

    size_t                      ev_cnt = trade_rows ? csilk_json_array_size(trade_rows) : 0;
    mf_portfolio_trade_event_t* events =
        ev_cnt > 0 ? (mf_portfolio_trade_event_t*)calloc(ev_cnt, sizeof(mf_portfolio_trade_event_t))
                   : NULL;

    quantity_t net_traded_qty = quantity_zero();
    decimal_t  cum_split_factor = decimal_one();
    if (trade_rows && ev_cnt > 0 && events) {
        for (size_t i = 0; i < ev_cnt; i++) {
            const csilk_json_t* r = csilk_json_array_get(trade_rows, i);
            events[i].asset_id = asset_id;
            const char* tp = csilk_json_get_string(r, "transaction_type");
            if (tp) {
                snprintf(events[i].type, sizeof(events[i].type), "%s", tp);
            }
            const char* td = csilk_json_get_string(r, "transaction_date");
            if (td && td[0]) {
                snprintf(events[i].tx_date, sizeof(events[i].tx_date), "%.*s", 10, td);
            }
            const char* ev_cur_s = csilk_json_get_string(r, "currency");
            currency_t ev_cur = (ev_cur_s && ev_cur_s[0]) ? currency_from_str(ev_cur_s) : asset_cur;
            events[i].quantity = db_get_quantity(r, "quantity");
            events[i].amount = db_get_money(r, "amount", ev_cur);
            events[i].price = db_get_price(r, "price_per_unit", ev_cur);
            events[i].fee = db_get_money(r, "fee", ev_cur);
            events[i].is_opening = (db_get_int(r, "is_opening") != 0);
            portfolio_internal_normalize_trade_event_currency(pool, &events[i], asset_cur);

            if (tp && (strcmp(tp, "buy") == 0 || strcmp(tp, "drip") == 0 ||
                       strcmp(tp, "stock_dividend") == 0)) {
                quantity_add(net_traded_qty, events[i].quantity, &net_traded_qty);
            } else if (tp && strcmp(tp, "sell") == 0) {
                quantity_sub(net_traded_qty, events[i].quantity, &net_traded_qty);
            } else if (tp &&
                       (strcmp(tp, "split") == 0 || strcmp(tp, "reverse_split") == 0) &&
                       decimal_cmp(events[i].quantity.units, decimal_one()) > 0) {
                bool      is_rev = (strcmp(tp, "reverse_split") == 0);
                decimal_t nq = decimal_zero();
                decimal_t nf = decimal_zero();
                decimal_t tmp = decimal_zero();
                if (is_rev) {
                    if (decimal_div(net_traded_qty.units,
                                    events[i].quantity.units,
                                    8,
                                    ROUND_HALF_UP,
                                    &nq) == DECIMAL_OK) {
                        net_traded_qty = quantity_from_decimal(nq);
                    }
                    if (decimal_div(
                            cum_split_factor, events[i].quantity.units, 8, ROUND_HALF_UP, &nf) ==
                        DECIMAL_OK) {
                        cum_split_factor = nf;
                    }
                } else {
                    if (decimal_mul(net_traded_qty.units, events[i].quantity.units, &tmp) ==
                            DECIMAL_OK &&
                        decimal_round(tmp, 8, ROUND_HALF_UP, &nq) == DECIMAL_OK) {
                        net_traded_qty = quantity_from_decimal(nq);
                    }
                    if (decimal_mul(cum_split_factor, events[i].quantity.units, &tmp) ==
                            DECIMAL_OK &&
                        decimal_round(tmp, 8, ROUND_HALF_UP, &nf) == DECIMAL_OK) {
                        cum_split_factor = nf;
                    }
                }
            }
        }
    }
    if (trade_rows) {
        csilk_json_free(trade_rows);
    }

    quantity_t opening_qty = quantity_zero();
    if (quantity_sub(curr_asset_qty, net_traded_qty, &opening_qty) != DECIMAL_OK ||
        quantity_is_negative(opening_qty)) {
        opening_qty = quantity_zero();
    } else if (quantity_is_positive(opening_qty) && decimal_is_positive(cum_split_factor) &&
               decimal_cmp(cum_split_factor, decimal_one()) != 0) {
        decimal_t unscaled = decimal_zero();
        if (decimal_div(opening_qty.units, cum_split_factor, 8, ROUND_HALF_UP, &unscaled) ==
            DECIMAL_OK) {
            opening_qty = quantity_from_decimal(unscaled);
        }
    }

    size_t                      px_cnt = price_rows ? csilk_json_array_size(price_rows) : 0;
    mf_portfolio_price_point_t* prices =
        px_cnt > 0 ? (mf_portfolio_price_point_t*)calloc(px_cnt, sizeof(mf_portfolio_price_point_t))
                   : NULL;
    size_t valid_px = 0;
    if (price_rows && px_cnt > 0 && prices) {
        for (size_t i = 0; i < px_cnt; i++) {
            const csilk_json_t* r = csilk_json_array_get(price_rows, i);
            const char*         pd = csilk_json_get_string(r, "price_date");
            price_t             pv = db_get_price(r, "price", asset_cur);
            price_t             ppv = db_get_price(r, "prev_price", asset_cur);
            if (!pd || strlen(pd) < 10 || !decimal_is_positive(pv.unit_price)) {
                continue;
            }
            mf_portfolio_price_point_t* dst = &prices[valid_px++];
            snprintf(dst->price_date, sizeof(dst->price_date), "%.*s", 10, pd);
            dst->price = pv;
            if (decimal_is_positive(ppv.unit_price)) {
                dst->prev_price = ppv;
            }
            dst->is_estimated = (db_get_int(r, "is_estimated") != 0);
        }
    }
    if (price_rows) {
        csilk_json_free(price_rows);
    }

    mf_portfolio_daily_pnl_row_t* rows = NULL;
    size_t                        row_count = 0;
    int                           replay_rc = mf_portfolio_rule_replay_daily_pnl(asset_id,
                                                       asset_cur,
                                                       opening_qty,
                                                       events,
                                                       ev_cnt,
                                                       prices,
                                                       valid_px,
                                                       from_date,
                                                       NULL,
                                                       &rows,
                                                       &row_count);
    free(events);
    free(prices);
    if (replay_rc != 0) {
        free(rows);
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_rebuild_daily_pnl", &scope) != 0) {
        free(rows);
        return -1;
    }

    if (portfolio_repo_delete_daily_pnl_by_asset_from(pool, asset_id, from_date) != 0) {
        db_tx_scope_rollback(pool, &scope);
        free(rows);
        return -1;
    }

    for (size_t i = 0; i < row_count; i++) {
        if (persist_daily_pnl_row(pool, asset_owner_id, ledger_id, asset_id, asset_cur, &rows[i]) !=
            0) {
            db_tx_scope_rollback(pool, &scope);
            free(rows);
            return -1;
        }
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        free(rows);
        return -1;
    }

    if (out_days_written) {
        *out_days_written = (int)row_count;
    }
    free(rows);
    return 0;
}

static bool
parse_month_range(const char* month, char out_start[16], char out_end[16])
{
    if (!month || strlen(month) < 7 || month[4] != '-') {
        return false;
    }
    int y = atoi(month);
    int m = atoi(month + 5);
    if (y < 1970 || y > 2100 || m < 1 || m > 12) {
        return false;
    }
    struct tm tm_next = {0};
    tm_next.tm_year = (m == 12 ? y + 1 : y) - 1900;
    tm_next.tm_mon = (m == 12 ? 0 : m);
    tm_next.tm_mday = 0; /* 上月最后一天 */
    tm_next.tm_isdst = -1;
    mktime(&tm_next);
    int last_day = tm_next.tm_mday;
    snprintf(out_start, 16, "%04d-%02d-01", y, m);
    snprintf(out_end, 16, "%04d-%02d-%02d", y, m, last_day);
    return true;
}

static money_t
convert_daily_amount_to_base(money_t    amt,
                             currency_t row_cur,
                             currency_t base_cur,
                             decimal_t  row_fx_to_cny,
                             bool       has_cny_override,
                             money_t    cny_override)
{
    if (currency_equals(row_cur, base_cur)) {
        return amt;
    }
    if (currency_equals(base_cur, CURRENCY_CNY)) {
        if (has_cny_override) {
            cny_override.currency = CURRENCY_CNY;
            return cny_override;
        }
        if (decimal_is_positive(row_fx_to_cny)) {
            rate_t  r = rate_from_decimal(row_fx_to_cny, row_cur, CURRENCY_CNY);
            money_t conv;
            if (rate_convert_money(amt, r, &conv) == DECIMAL_OK) {
                return conv;
            }
        }
    }
    rate_t  r = exchange_rate_get_rate(row_cur, base_cur);
    money_t conv = money_zero(base_cur);
    rate_convert_money(amt, r, &conv);
    return conv;
}

int
portfolio_usecase_get_daily_pnl_history(csilk_db_pool_t*                        db_pool,
                                        const query_daily_pnl_cmd_t* cmd,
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

    char start_date[16] = {0};
    char end_date[16] = {0};
    if (!parse_month_range(cmd->month, start_date, end_date)) {
        int days = cmd->days > 0 ? cmd->days : 30;
        if (days > 365) {
            days = 365;
        }
        time_t    now_t = time(NULL);
        struct tm tm_end, tm_start;
        localtime_r(&now_t, &tm_end);
        strftime(end_date, sizeof(end_date), "%Y-%m-%d", &tm_end);
        tm_start = tm_end;
        tm_start.tm_mday -= (days - 1);
        mktime(&tm_start);
        strftime(start_date, sizeof(start_date), "%Y-%m-%d", &tm_start);
    }

    const char* base_s = (cmd->base_currency && cmd->base_currency[0]) ? cmd->base_currency : "CNY";
    currency_t  base_cur = currency_from_str(base_s);

    csilk_json_t* rows = portfolio_repo_get_daily_pnl_history(
        db_pool, cmd->user_id, cmd->ledger_id, cmd->asset_id, start_date, end_date);
    if (!rows) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询每日盈亏历史失败");
        return -1;
    }

    money_t       period_pnl = money_zero(base_cur);
    int           win_days = 0;
    int           loss_days = 0;
    int           flat_days = 0;
    bool          has_max_gain = false;
    bool          has_max_loss = false;
    char          max_gain_date[16] = {0};
    char          max_loss_date[16] = {0};
    money_t       max_gain_val = money_zero(base_cur);
    money_t       max_loss_val = money_zero(base_cur);
    csilk_json_t* days_arr = csilk_json_array();

    size_t n = csilk_json_array_size(rows);
    size_t idx = 0;
    while (idx < n) {
        const csilk_json_t* first = csilk_json_array_get(rows, idx);
        const char*         cur_date = csilk_json_get_string(first, "pnl_date");
        if (!cur_date || !cur_date[0]) {
            idx++;
            continue;
        }

        money_t       day_pnl = money_zero(base_cur);
        money_t       day_prev_mv = money_zero(base_cur);
        money_t       day_mv = money_zero(base_cur);
        bool          day_estimated = false;
        bool          day_opening = false;
        csilk_json_t* items_arr = csilk_json_array();

        while (idx < n) {
            const csilk_json_t* r = csilk_json_array_get(rows, idx);
            const char*         pd = csilk_json_get_string(r, "pnl_date");
            if (!pd || strcmp(pd, cur_date) != 0) {
                break;
            }

            const char* cur_str = csilk_json_get_string(r, "currency");
            currency_t  rcur = currency_from_str((cur_str && cur_str[0]) ? cur_str : "CNY");
            decimal_t   fx_to_cny = db_get_decimal(r, "fx_rate_to_cny");
            money_t     m_pnl = db_get_money(r, "daily_pnl", rcur);
            money_t     m_pnl_cny = db_get_money(r, "daily_pnl_cny", CURRENCY_CNY);
            money_t     m_prev_mv = db_get_money(r, "prev_market_value", rcur);
            money_t     m_mv = db_get_money(r, "market_value", rcur);
            quantity_t  row_qty = db_get_quantity(r, "quantity");
            price_t     row_prev_nv = db_get_price(r, "prev_net_value", rcur);
            price_t     row_nv = db_get_price(r, "net_value", rcur);
            double      raw_pnl = money_to_double(m_pnl);
            bool        est = db_get_int(r, "is_estimated") != 0;
            bool        item_opening = db_get_int(r, "is_opening_day") != 0;
            if (est) {
                day_estimated = true;
            }
            if (item_opening) {
                day_opening = true;
            }

            money_t conv_pnl =
                convert_daily_amount_to_base(m_pnl, rcur, base_cur, fx_to_cny, true, m_pnl_cny);
            money_t conv_prev_mv = convert_daily_amount_to_base(
                m_prev_mv, rcur, base_cur, fx_to_cny, false, money_zero(CURRENCY_CNY));
            money_t conv_mv = convert_daily_amount_to_base(
                m_mv, rcur, base_cur, fx_to_cny, false, money_zero(CURRENCY_CNY));

            money_add(day_pnl, conv_pnl, &day_pnl);
            money_add(day_prev_mv, conv_prev_mv, &day_prev_mv);
            money_add(day_mv, conv_mv, &day_mv);

            csilk_json_t* it = csilk_json_object();
            csilk_json_add_number(it, "asset_id", (double)db_get_int(r, "asset_id"));
            const char* aname = csilk_json_get_string(r, "name");
            const char* asym = csilk_json_get_string(r, "symbol");
            const char* atype = csilk_json_get_string(r, "asset_type");
            csilk_json_add_string(it, "name", aname ? aname : "");
            csilk_json_add_string(it, "symbol", asym ? asym : "");
            csilk_json_add_string(it, "asset_type", atype ? atype : "");
            csilk_json_add_string(it, "currency", currency_code(&rcur));
            csilk_json_add_number(
                it, "quantity", mf_round_to_decimals(quantity_to_double(row_qty), 4));
            csilk_json_add_number(
                it, "prev_net_value", mf_round_to_decimals(price_to_double(row_prev_nv), 4));
            csilk_json_add_number(
                it, "net_value", mf_round_to_decimals(price_to_double(row_nv), 4));
            csilk_json_add_number(it, "daily_pnl", mf_round_to_decimals(raw_pnl, 2));
            percentage_t row_pct = db_get_percentage(r, "daily_pnl_pct");
            csilk_json_add_number(
                it, "daily_pnl_pct", mf_round_to_decimals(percentage_to_double(row_pct), 2));
            csilk_json_add_number(
                it, "daily_pnl_base", mf_round_to_decimals(money_to_double(conv_pnl), 2));
            csilk_json_add_bool(it, "is_estimated", est);
            csilk_json_add_bool(it, "is_opening_day", item_opening);
            csilk_json_array_append(items_arr, it);

            idx++;
        }

        double       day_pct = 0.0;
        percentage_t dpct;
        if (money_is_positive(day_prev_mv) &&
            percentage_calc(day_pnl, day_prev_mv, 4, ROUND_HALF_UP, &dpct) == DECIMAL_OK) {
            day_pct = percentage_to_double(dpct);
        }

        money_add(period_pnl, day_pnl, &period_pnl);
        bool pure_opening_zero_day =
            day_opening && money_is_zero(day_prev_mv) && money_is_zero(day_pnl);
        if (!pure_opening_zero_day) {
            if (money_is_positive(day_pnl)) {
                win_days++;
            } else if (money_is_negative(day_pnl)) {
                loss_days++;
            } else {
                flat_days++;
            }

            if (!has_max_gain || money_cmp(day_pnl, max_gain_val) > 0) {
                has_max_gain = true;
                max_gain_val = day_pnl;
                snprintf(max_gain_date, sizeof(max_gain_date), "%.*s", 10, cur_date);
            }
            if (!has_max_loss || money_cmp(day_pnl, max_loss_val) < 0) {
                has_max_loss = true;
                max_loss_val = day_pnl;
                snprintf(max_loss_date, sizeof(max_loss_date), "%.*s", 10, cur_date);
            }
        }

        csilk_json_t* day_obj = csilk_json_object();
        csilk_json_add_string(day_obj, "date", cur_date);
        csilk_json_add_number(
            day_obj, "daily_pnl", mf_round_to_decimals(money_to_double(day_pnl), 2));
        csilk_json_add_number(day_obj, "daily_pnl_pct", mf_round_to_decimals(day_pct, 2));
        csilk_json_add_number(
            day_obj, "market_value", mf_round_to_decimals(money_to_double(day_mv), 2));
        csilk_json_add_number(
            day_obj, "prev_market_value", mf_round_to_decimals(money_to_double(day_prev_mv), 2));
        csilk_json_add_bool(day_obj, "is_estimated", day_estimated);
        csilk_json_add_bool(day_obj, "is_opening_day", day_opening);
        csilk_json_add_array(day_obj, "items", items_arr);
        csilk_json_array_append(days_arr, day_obj);
    }

    csilk_json_free(rows);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_string(resp, "start_date", start_date);
    csilk_json_add_string(resp, "end_date", end_date);
    csilk_json_add_string(resp, "base_currency", currency_code(&base_cur));
    csilk_json_add_number(resp, "period_pnl", mf_round_to_decimals(money_to_double(period_pnl), 2));
    csilk_json_add_number(resp, "win_days", (double)win_days);
    csilk_json_add_number(resp, "loss_days", (double)loss_days);
    csilk_json_add_number(resp, "flat_days", (double)flat_days);

    if (has_max_gain) {
        csilk_json_t* mg = csilk_json_object();
        csilk_json_add_string(mg, "date", max_gain_date);
        csilk_json_add_number(
            mg, "daily_pnl", mf_round_to_decimals(money_to_double(max_gain_val), 2));
        csilk_json_add_object(resp, "max_gain_day", mg);
    } else {
        csilk_json_add_null(resp, "max_gain_day");
    }

    if (has_max_loss) {
        csilk_json_t* ml = csilk_json_object();
        csilk_json_add_string(ml, "date", max_loss_date);
        csilk_json_add_number(
            ml, "daily_pnl", mf_round_to_decimals(money_to_double(max_loss_val), 2));
        csilk_json_add_object(resp, "max_loss_day", ml);
    } else {
        csilk_json_add_null(resp, "max_loss_day");
    }

    csilk_json_add_array(resp, "days", days_arr);
    char latest_pnl_date[16] = {0};
    if (portfolio_repo_get_latest_daily_pnl_date(
            db_pool, cmd->user_id, cmd->ledger_id, cmd->asset_id, latest_pnl_date) == 0 &&
        latest_pnl_date[0] != '\0') {
        csilk_json_add_string(resp, "latest_pnl_date", latest_pnl_date);
    } else {
        csilk_json_add_null(resp, "latest_pnl_date");
    }
    *out_resp = resp;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
