#include "application/portfolio/usecases.h"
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

/* 历史价格回补时，单日价格涨跌幅异常阈值（超过此比例视为错误数据，予以跳过） */
#define MF_BACKFILL_PRICE_JUMP_MAX 0.50  /* 50% */

typedef struct {
    int64_t   id;
    decimal_t current_value;
    char      currency[16];
    char      created_date[16];
    int       is_liability;
} trend_asset_t;

typedef struct {
    int64_t   asset_id;
    decimal_t delta;
    char      log_date[16];
} trend_log_t;

static csilk_json_t*
portfolio_usecase_build_trend_30d(void* pool, int64_t user_id, int64_t ledger_id)
{
    time_t    now = time(NULL);
    struct tm cur_tm;
    localtime_r(&now, &cur_tm);
    char dates[30][16];
    for (int i = 0; i < 30; i++) {
        struct tm tm = cur_tm;
        tm.tm_mday -= (29 - i);
        mktime(&tm);
        strftime(dates[i], sizeof(dates[i]), "%Y-%m-%d", &tm);
    }

    csilk_json_t*  asset_rows = portfolio_repo_get_trend_assets(pool, user_id, ledger_id);
    size_t         num_assets = asset_rows ? csilk_json_array_size(asset_rows) : 0;
    trend_asset_t* assets =
        num_assets > 0 ? (trend_asset_t*)calloc(num_assets, sizeof(trend_asset_t)) : NULL;
    for (size_t i = 0; i < num_assets; i++) {
        csilk_json_t* r = csilk_json_array_get(asset_rows, i);
        assets[i].id = db_get_int(r, "id");
        assets[i].current_value = db_get_decimal(r, "current_value");
        const char* cur = csilk_json_get_string(r, "currency");
        snprintf(assets[i].currency, sizeof(assets[i].currency), "%s", cur ? cur : "CNY");
        const char* cd = csilk_json_get_string(r, "created_date");
        snprintf(
            assets[i].created_date, sizeof(assets[i].created_date), "%s", cd ? cd : "1970-01-01");
        const char* atype = csilk_json_get_string(r, "asset_type");
        assets[i].is_liability =
            (atype && (strcmp(atype, "loan") == 0 || strcmp(atype, "credit_card") == 0 ||
                       strcmp(atype, "other_liability") == 0));
    }
    if (asset_rows) {
        csilk_json_free(asset_rows);
    }

    csilk_json_t* log_rows =
        portfolio_repo_get_trend_balance_logs(pool, user_id, ledger_id, dates[0]);
    size_t       num_logs = log_rows ? csilk_json_array_size(log_rows) : 0;
    trend_log_t* logs = num_logs > 0 ? (trend_log_t*)calloc(num_logs, sizeof(trend_log_t)) : NULL;
    for (size_t i = 0; i < num_logs; i++) {
        csilk_json_t* r = csilk_json_array_get(log_rows, i);
        logs[i].asset_id = db_get_int(r, "asset_id");
        logs[i].delta = db_get_decimal(r, "delta");
        const char* ld = csilk_json_get_string(r, "log_date");
        snprintf(logs[i].log_date, sizeof(logs[i].log_date), "%s", ld ? ld : "");
    }
    if (log_rows) {
        csilk_json_free(log_rows);
    }

    decimal_t day_assets[30];
    decimal_t day_liabs[30];
    for (int d = 0; d < 30; d++) {
        day_assets[d] = decimal_zero();
        day_liabs[d] = decimal_zero();
    }

    for (int d = 0; d < 30; d++) {
        const char* target_date = dates[d];
        for (size_t a = 0; a < num_assets; a++) {
            if (strcmp(assets[a].created_date, target_date) > 0) {
                continue;
            }
            decimal_t val = assets[a].current_value;
            for (size_t l = 0; l < num_logs; l++) {
                if (logs[l].asset_id == assets[a].id && strcmp(logs[l].log_date, target_date) > 0) {
                    decimal_t next_val;
                    if (decimal_sub(val, logs[l].delta, &next_val) == DECIMAL_OK) {
                        val = next_val;
                    }
                }
            }
            currency_t acur = currency_from_str(assets[a].currency);
            decimal_t  conv_val = val;
            if (!currency_equals(acur, CURRENCY_CNY)) {
                decimal_t rate_dec = decimal_one();
                if (exchange_rate_get_historical_or_latest_dec(
                        (csilk_db_pool_t*)pool, acur, target_date, &rate_dec) != 0 ||
                    !decimal_is_positive(rate_dec)) {
                    rate_dec = decimal_one();
                }
                if (decimal_mul(val, rate_dec, &conv_val) != DECIMAL_OK) {
                    continue;
                }
            }
            if (assets[a].is_liability) {
                decimal_t abs_conv = decimal_abs(conv_val);
                decimal_t next_liab;
                if (decimal_add(day_liabs[d], abs_conv, &next_liab) == DECIMAL_OK) {
                    day_liabs[d] = next_liab;
                }
            } else {
                decimal_t next_asset;
                if (decimal_add(day_assets[d], conv_val, &next_asset) == DECIMAL_OK) {
                    day_assets[d] = next_asset;
                }
            }
        }
    }

    if (assets) {
        free(assets);
    }
    if (logs) {
        free(logs);
    }

    csilk_json_t* trend_arr = csilk_json_array();
    for (int d = 0; d < 30; d++) {
        decimal_t net_worth_d = decimal_zero();
        if (decimal_sub(day_assets[d], day_liabs[d], &net_worth_d) != DECIMAL_OK) {
            net_worth_d = day_assets[d];
        }
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "date", dates[d]);
        csilk_json_add_number(
            item, "total_assets", mf_round_to_decimals(decimal_to_double(day_assets[d]), 2));
        csilk_json_add_number(
            item, "total_liabilities", mf_round_to_decimals(decimal_to_double(day_liabs[d]), 2));
        csilk_json_add_number(
            item, "net_worth", mf_round_to_decimals(decimal_to_double(net_worth_d), 2));
        csilk_json_array_append(trend_arr, item);
    }
    return trend_arr;
}

int
portfolio_usecase_get_current_holdings_totals_m(void*      pool,
                                                int64_t    user_id,
                                                int64_t    ledger_id,
                                                currency_t base_currency,
                                                money_t*   out_cost,
                                                money_t*   out_market)
{
    if (!out_cost || !out_market || !pool) {
        return -1;
    }
    *out_cost = money_zero(base_currency);
    *out_market = money_zero(base_currency);

    csilk_json_t* pos_rows = portfolio_repo_get_holdings_raw(pool, user_id, ledger_id);
    if (!pos_rows) {
        return -1;
    }

    size_t count = csilk_json_array_size(pos_rows);
    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* row = csilk_json_array_get(pos_rows, i);
        const char*         cur = csilk_json_get_string(row, "currency");
        currency_t          c = currency_from_str(cur ? cur : "CNY");
        money_t             cost = db_get_money(row, "cost_basis", c);
        money_t             mkt = db_get_money(row, "current_value", c);
        money_t             ccost = exchange_rate_convert_m(cost, base_currency);
        money_t             cmkt = exchange_rate_convert_m(mkt, base_currency);
        money_t             sum_cost, sum_mkt;
        if (money_add(*out_cost, ccost, &sum_cost) == DECIMAL_OK) {
            *out_cost = sum_cost;
        }
        if (money_add(*out_market, cmkt, &sum_mkt) == DECIMAL_OK) {
            *out_market = sum_mkt;
        }
    }

    csilk_json_free(pos_rows);
    return 0;
}

static void
normalize_money_to_currency(void* pool, money_t* m, currency_t target_cur, const char* tx_date)
{
    if (!m || currency_equals(m->currency, target_cur) || money_is_zero(*m)) {
        if (m) {
            m->currency = target_cur;
        }
        return;
    }
    decimal_t d_src = decimal_zero();
    decimal_t d_dst = decimal_zero();
    if (exchange_rate_get_historical_or_latest_dec(
            (csilk_db_pool_t*)pool, m->currency, tx_date, &d_src) == 0 &&
        exchange_rate_get_historical_or_latest_dec(
            (csilk_db_pool_t*)pool, target_cur, tx_date, &d_dst) == 0 &&
        decimal_is_positive(d_src) && decimal_is_positive(d_dst)) {
        decimal_t factor;
        if (decimal_div(d_src, d_dst, 8, ROUND_HALF_UP, &factor) == DECIMAL_OK) {
            rate_t  r = rate_from_decimal(factor, m->currency, target_cur);
            money_t conv;
            if (rate_convert_money(*m, r, &conv) == DECIMAL_OK) {
                *m = conv;
                return;
            }
        }
    }
    *m = money_zero(target_cur);
}

static void
normalize_price_to_currency(void* pool, price_t* p, currency_t target_cur, const char* tx_date)
{
    if (!p || currency_equals(p->currency, target_cur) || !decimal_is_positive(p->unit_price)) {
        if (p) {
            p->currency = target_cur;
        }
        return;
    }
    decimal_t d_src = decimal_zero();
    decimal_t d_dst = decimal_zero();
    if (exchange_rate_get_historical_or_latest_dec(
            (csilk_db_pool_t*)pool, p->currency, tx_date, &d_src) == 0 &&
        exchange_rate_get_historical_or_latest_dec(
            (csilk_db_pool_t*)pool, target_cur, tx_date, &d_dst) == 0 &&
        decimal_is_positive(d_src) && decimal_is_positive(d_dst)) {
        decimal_t factor, prod, rounded;
        if (decimal_div(d_src, d_dst, 8, ROUND_HALF_UP, &factor) == DECIMAL_OK &&
            decimal_mul(p->unit_price, factor, &prod) == DECIMAL_OK &&
            decimal_round(prod, 8, ROUND_HALF_UP, &rounded) == DECIMAL_OK) {
            *p = price_from_decimal(rounded, target_cur);
            return;
        }
    }
    *p = price_zero(target_cur);
}

static void
normalize_trade_event_currency(void* pool, mf_portfolio_trade_event_t* ev, currency_t asset_cur)
{
    if (!ev) {
        return;
    }
    normalize_money_to_currency(pool, &ev->amount, asset_cur, ev->tx_date);
    normalize_money_to_currency(pool, &ev->fee, asset_cur, ev->tx_date);
    normalize_price_to_currency(pool, &ev->price, asset_cur, ev->tx_date);
}

int
portfolio_usecase_get_holdings(void*                        db_pool,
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

    mf_holding_item_t* items = NULL;
    size_t             item_count = 0;
    if (mf_portfolio_repo_get_holdings(
            db_pool, cmd->user_id, cmd->ledger_id, &items, &item_count) != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询持仓标的失败");
        return -1;
    }

    mf_portfolio_trade_event_t* events = NULL;
    size_t                      event_count = 0;
    if (mf_portfolio_repo_get_trade_events(
            db_pool, cmd->user_id, cmd->ledger_id, &events, &event_count) != 0) {
        mf_portfolio_repo_free_holdings(items, item_count);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询交易事实流水失败");
        return -1;
    }

    /* 将异币种交易流水折算至标的币种，防止跨币种相加在域层被静默丢弃 */
    if (events && event_count > 0 && items && item_count > 0) {
        for (size_t i = 0; i < event_count; i++) {
            for (size_t j = 0; j < item_count; j++) {
                if (events[i].asset_id == items[j].asset_id) {
                    normalize_trade_event_currency(db_pool, &events[i], items[j].currency);
                    break;
                }
            }
        }
    }

    /* 纯领域规则：重放交易计算持仓盈亏 */
    mf_portfolio_rule_apply_trade_events(items, item_count, events, event_count);

    price_t* nav_bar_prices = item_count > 0 ? (price_t*)calloc(item_count, sizeof(price_t)) : NULL;

    /* 补充最新净值日期、上一净值日净值与估值标记 */
    csilk_json_t* nav_pairs =
        portfolio_repo_get_latest_nav_pairs(db_pool, cmd->user_id, cmd->ledger_id);
    if (nav_pairs) {
        size_t np_cnt = csilk_json_array_size(nav_pairs);
        for (size_t i = 0; i < np_cnt; i++) {
            const csilk_json_t* row = csilk_json_array_get(nav_pairs, i);
            int64_t             aid = db_get_int(row, "asset_id");
            int64_t             rn = db_get_int(row, "rn");
            const char*         pd = csilk_json_get_string(row, "price_date");
            int                 est = (int)db_get_int(row, "is_estimated");

            for (size_t j = 0; j < item_count; j++) {
                if (items[j].asset_id != aid) {
                    continue;
                }
                price_t p = db_get_price(row, "price", items[j].currency);
                price_t pp = db_get_price(row, "prev_price", items[j].currency);
                if (rn == 1) {
                    if (pd && pd[0]) {
                        snprintf(items[j].nav_date, sizeof(items[j].nav_date), "%.*s", 10, pd);
                    }
                    items[j].is_estimated = (est != 0);
                    if (nav_bar_prices && decimal_is_positive(p.unit_price)) {
                        nav_bar_prices[j] = p;
                    }
                    if (decimal_is_positive(pp.unit_price)) {
                        items[j].prev_net_value = pp;
                    }
                } else if (rn == 2) {
                    if (pd && pd[0]) {
                        snprintf(
                            items[j].prev_nav_date, sizeof(items[j].prev_nav_date), "%.*s", 10, pd);
                    }
                    if (!decimal_is_positive(items[j].prev_net_value.unit_price) &&
                        decimal_is_positive(p.unit_price)) {
                        items[j].prev_net_value = p;
                    }
                }
                break;
            }
        }
        csilk_json_free(nav_pairs);
    }

    char today_str[16];
    {
        time_t    now_t = time(NULL);
        struct tm tm_now;
        localtime_r(&now_t, &tm_now);
        strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);
    }
    /* 当标的最新净值日期滞后于今日时，使用 nav_date 当日行情收盘价计算当日盈亏，
     * 防止今日盘前买入覆写 assets.net_value 后污染昨日净值日盈亏。 */
    mf_holding_item_t* daily_items =
        item_count > 0 ? (mf_holding_item_t*)calloc(item_count, sizeof(mf_holding_item_t)) : NULL;
    if (daily_items) {
        memcpy(daily_items, items, item_count * sizeof(mf_holding_item_t));
        for (size_t j = 0; j < item_count; j++) {
            if (nav_bar_prices && decimal_is_positive(nav_bar_prices[j].unit_price) &&
                items[j].nav_date[0] != '\0' && strcmp(items[j].nav_date, today_str) < 0) {
                daily_items[j].net_value = nav_bar_prices[j];
            }
        }
        mf_portfolio_rule_calc_daily_pnl(daily_items, item_count, events, event_count, today_str);
        for (size_t j = 0; j < item_count; j++) {
            items[j].nav_updated_today = daily_items[j].nav_updated_today;
            items[j].has_daily_pnl = daily_items[j].has_daily_pnl;
            items[j].is_opening_day = daily_items[j].is_opening_day;
            items[j].prev_market_value = daily_items[j].prev_market_value;
            items[j].daily_pnl = daily_items[j].daily_pnl;
            items[j].daily_pnl_pct = daily_items[j].daily_pnl_pct;
            items[j].daily_pnl_pct_dec = daily_items[j].daily_pnl_pct_dec;
        }
        free(daily_items);
    } else {
        mf_portfolio_rule_calc_daily_pnl(items, item_count, events, event_count, today_str);
    }
    free(nav_bar_prices);

    /* 纯领域规则：聚合组合整体汇总（构建汇率表支持跨币种无损折算） */
    currency_t base_cur = currency_from_str(cmd->base_currency ? cmd->base_currency : "CNY");
    mf_fx_rate_table_t fx_table;
    mf_fx_rate_table_init(&fx_table);
    for (size_t i = 0; i < item_count; i++) {
        if (!currency_equals(items[i].currency, base_cur)) {
            rate_t r = exchange_rate_get_rate(items[i].currency, base_cur);
            mf_fx_rate_table_add(&fx_table, items[i].currency, base_cur, r);
        }
    }
    mf_portfolio_summary_t summary = {0};
    mf_portfolio_rule_aggregate_summary(items, item_count, base_cur, &fx_table, &summary);
    mf_fx_rate_table_free(&fx_table);

    /* 组装响应 DTO */
    csilk_json_t* holdings_arr = csilk_json_array();
    for (size_t i = 0; i < item_count; i++) {
        const mf_holding_item_t* it = &items[i];
        csilk_json_t*            h = csilk_json_object();
        csilk_json_add_number(h, "asset_id", (double)it->asset_id);
        csilk_json_add_string(h, "name", it->name);
        csilk_json_add_string(h, "symbol", it->symbol);
        csilk_json_add_string(h, "asset_type", it->asset_type);
        csilk_json_add_string(h, "currency", currency_code(&it->currency));
        csilk_json_add_number(
            h, "quantity", mf_round_to_decimals(quantity_to_double(it->quantity), 4));
        csilk_json_add_number(
            h, "net_value", mf_round_to_decimals(price_to_double(it->net_value), 4));
        csilk_json_add_number(
            h, "prev_net_value", mf_round_to_decimals(price_to_double(it->prev_net_value), 4));
        csilk_json_add_string(h, "nav_date", it->nav_date);
        csilk_json_add_string(h, "prev_nav_date", it->prev_nav_date);
        csilk_json_add_bool(h, "is_estimated", it->is_estimated);
        csilk_json_add_bool(h, "nav_updated_today", it->nav_updated_today);
        csilk_json_add_bool(h, "has_daily_pnl", it->has_daily_pnl);
        csilk_json_add_bool(h, "is_opening_day", it->is_opening_day);
        csilk_json_add_number(
            h, "daily_pnl", mf_round_to_decimals(money_to_double(it->daily_pnl), 2));
        csilk_json_add_number(h, "daily_pnl_pct", mf_round_to_decimals(it->daily_pnl_pct, 2));
        csilk_json_add_number(
            h, "cost_basis", mf_round_to_decimals(money_to_double(it->cost_basis), 2));
        csilk_json_add_number(
            h, "current_value", mf_round_to_decimals(money_to_double(it->market_value), 2));
        csilk_json_add_number(
            h, "floating_pnl", mf_round_to_decimals(money_to_double(it->floating_pnl), 2));
        csilk_json_add_number(h, "floating_pct", mf_round_to_decimals(it->floating_pct, 2));
        csilk_json_add_number(
            h, "realized_pnl", mf_round_to_decimals(money_to_double(it->realized_pnl), 2));
        csilk_json_array_append(holdings_arr, h);
    }

    csilk_json_t* summary_obj = csilk_json_object();
    csilk_json_add_number(summary_obj,
                          "total_market_value",
                          mf_round_to_decimals(money_to_double(summary.total_market_value), 2));
    csilk_json_add_number(summary_obj,
                          "total_cost_basis",
                          mf_round_to_decimals(money_to_double(summary.total_cost_basis), 2));
    csilk_json_add_number(summary_obj,
                          "total_floating_pnl",
                          mf_round_to_decimals(money_to_double(summary.total_floating_pnl), 2));
    csilk_json_add_number(summary_obj,
                          "total_realized_pnl",
                          mf_round_to_decimals(money_to_double(summary.total_realized_pnl), 2));
    csilk_json_add_number(
        summary_obj, "floating_pct", mf_round_to_decimals(summary.floating_pct, 2));
    csilk_json_add_number(summary_obj,
                          "total_daily_pnl",
                          mf_round_to_decimals(money_to_double(summary.total_daily_pnl), 2));
    csilk_json_add_number(
        summary_obj, "daily_pnl_pct", mf_round_to_decimals(summary.daily_pnl_pct, 2));
    csilk_json_add_number(summary_obj, "updated_today_count", (double)summary.updated_today_count);
    csilk_json_add_number(
        summary_obj, "estimated_today_count", (double)summary.estimated_today_count);
    csilk_json_add_number(
        summary_obj, "active_holding_count", (double)summary.active_holding_count);
    csilk_json_add_string(summary_obj, "latest_nav_date", summary.latest_nav_date);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_object(resp, "summary", summary_obj);
    csilk_json_add_array(resp, "holdings", holdings_arr);

    mf_portfolio_repo_free_trade_events(events, event_count);
    mf_portfolio_repo_free_holdings(items, item_count);

    *out_resp = resp;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
portfolio_usecase_get_performance(void*                        db_pool,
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

            money_t conv_realized = exchange_rate_convert_m(realized_m, base_cur);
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
            money_t conv_realized = exchange_rate_convert_m(realized_m, base_cur);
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
            money_t conv_realized = exchange_rate_convert_m(realized_m, base_cur);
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

int
portfolio_usecase_get_dashboard_summary(void*                        db_pool,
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

    csilk_json_t* rows = portfolio_repo_get_category_assets(db_pool, cmd->user_id, cmd->ledger_id);
    if (!rows) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询失败");
        return -1;
    }

    currency_t base_cur = currency_from_str(cmd->base_currency ? cmd->base_currency : "CNY");

    typedef struct {
        char    name[128];
        money_t value;
    } cat_item_t;

    cat_item_t cat_arr[128];
    int        cat_count = 0;
    money_t    total_assets_m = money_zero(base_cur);
    size_t     n = csilk_json_array_size(rows);

    for (size_t i = 0; i < n; i++) {
        csilk_json_t* row = csilk_json_array_get(rows, i);
        const char*   cat_name = csilk_json_get_string(row, "category_name");
        const char*   cur = csilk_json_get_string(row, "currency");
        currency_t    c = currency_from_str(cur ? cur : "CNY");
        money_t       amt = db_get_money(row, "value", c);
        money_t       conv = exchange_rate_convert_m(amt, base_cur);
        money_t       acc;
        if (money_add(total_assets_m, conv, &acc) == DECIMAL_OK) {
            total_assets_m = acc;
        }
        if (cat_name) {
            int found = -1;
            for (int k = 0; k < cat_count; k++) {
                if (strcmp(cat_arr[k].name, cat_name) == 0) {
                    found = k;
                    break;
                }
            }
            if (found >= 0) {
                if (money_add(cat_arr[found].value, conv, &acc) == DECIMAL_OK) {
                    cat_arr[found].value = acc;
                }
            } else if (cat_count < 128) {
                strncpy(cat_arr[cat_count].name, cat_name, sizeof(cat_arr[0].name) - 1);
                cat_arr[cat_count].name[sizeof(cat_arr[0].name) - 1] = '\0';
                cat_arr[cat_count].value = conv;
                cat_count++;
            }
        }
    }
    csilk_json_free(rows);

    csilk_json_t* breakdown = csilk_json_array();
    for (int k = 0; k < cat_count; k++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "category", cat_arr[k].name);
        csilk_json_add_number(
            item, "value", mf_round_to_decimals(money_to_double(cat_arr[k].value), 2));
        csilk_json_array_append(breakdown, item);
    }

    money_t       total_liabilities_m = money_zero(base_cur);
    csilk_json_t* liab_rows =
        portfolio_repo_get_liability_assets(db_pool, cmd->user_id, cmd->ledger_id);
    if (!liab_rows) {
        csilk_json_free(breakdown);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "查询失败");
        return -1;
    }
    size_t n_liab = csilk_json_array_size(liab_rows);
    for (size_t i = 0; i < n_liab; i++) {
        csilk_json_t* row = csilk_json_array_get(liab_rows, i);
        const char*   cur = csilk_json_get_string(row, "currency");
        currency_t    c = currency_from_str(cur ? cur : "CNY");
        money_t       amt = money_abs(db_get_money(row, "current_value", c));
        money_t       conv = exchange_rate_convert_m(amt, base_cur);
        money_t       acc;
        if (money_add(total_liabilities_m, conv, &acc) == DECIMAL_OK) {
            total_liabilities_m = acc;
        }
    }
    csilk_json_free(liab_rows);

    money_t net_worth_m;
    if (money_sub(total_assets_m, total_liabilities_m, &net_worth_m) != DECIMAL_OK) {
        net_worth_m = total_assets_m;
    }

    csilk_json_t* recent_tx =
        portfolio_repo_get_recent_transactions(db_pool, cmd->user_id, cmd->ledger_id, 5);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(
        resp, "total_assets", mf_round_to_decimals(money_to_double(total_assets_m), 2));
    csilk_json_add_number(
        resp, "total_liabilities", mf_round_to_decimals(money_to_double(total_liabilities_m), 2));
    csilk_json_add_number(resp, "net_worth", mf_round_to_decimals(money_to_double(net_worth_m), 2));
    csilk_json_add_array(resp, "category_breakdown", breakdown);
    csilk_json_add_array(resp, "recent_transactions", recent_tx ? recent_tx : csilk_json_array());

    csilk_json_t* trend_arr =
        portfolio_usecase_build_trend_30d(db_pool, cmd->user_id, cmd->ledger_id);
    csilk_json_add_array(resp, "trend", trend_arr ? trend_arr : csilk_json_array());

    *out_resp = resp;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

static int
persist_daily_pnl_row(void*                               pool,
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
                (csilk_db_pool_t*)pool, asset_cur, row->pnl_date, &fx_dec) == 0 &&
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
portfolio_usecase_compute_asset_daily_pnl(void*              pool,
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
            normalize_trade_event_currency(pool, &day_events[i], io_item->currency);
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
portfolio_usecase_record_asset_daily_pnl(void*       pool,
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
    void* pool, int64_t user_id, int64_t asset_id, const char* from_date, int* out_days_written)
{
    if (out_days_written) {
        *out_days_written = 0;
    }
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }

    csilk_json_t* asset_rows = asset_get_raw((csilk_db_pool_t*)pool, user_id, asset_id);
    if (!asset_rows || csilk_json_array_size(asset_rows) == 0) {
        if (asset_rows) {
            csilk_json_free(asset_rows);
        }
        return -1;
    }
    const csilk_json_t* asset_row = csilk_json_array_get(asset_rows, 0);
    int64_t             ledger_id = db_get_int(asset_row, "ledger_id");
    const char*         cur_s = csilk_json_get_string(asset_row, "currency");
    currency_t          asset_cur = currency_from_str((cur_s && cur_s[0]) ? cur_s : "CNY");
    quantity_t          curr_asset_qty = db_get_quantity(asset_row, "quantity");
    csilk_json_free(asset_rows);

    csilk_json_t* trade_rows = portfolio_repo_get_asset_all_trades(pool, user_id, asset_id);
    csilk_json_t* price_rows = portfolio_repo_get_asset_price_series(pool, asset_id);

    size_t                      ev_cnt = trade_rows ? csilk_json_array_size(trade_rows) : 0;
    mf_portfolio_trade_event_t* events =
        ev_cnt > 0 ? (mf_portfolio_trade_event_t*)calloc(ev_cnt, sizeof(mf_portfolio_trade_event_t))
                   : NULL;

    quantity_t net_traded_qty = quantity_zero();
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
            normalize_trade_event_currency(pool, &events[i], asset_cur);

            if (tp && strcmp(tp, "buy") == 0) {
                quantity_add(net_traded_qty, events[i].quantity, &net_traded_qty);
            } else if (tp && strcmp(tp, "sell") == 0) {
                quantity_sub(net_traded_qty, events[i].quantity, &net_traded_qty);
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
    }

    size_t                      px_cnt = price_rows ? csilk_json_array_size(price_rows) : 0;
    mf_portfolio_price_point_t* prices =
        px_cnt > 0 ? (mf_portfolio_price_point_t*)calloc(px_cnt, sizeof(mf_portfolio_price_point_t))
                   : NULL;
    size_t valid_px = 0;
    double prev_price_val = 0.0;
    bool   has_prev_price = false;
    if (price_rows && px_cnt > 0 && prices) {
        for (size_t i = 0; i < px_cnt; i++) {
            const csilk_json_t* r = csilk_json_array_get(price_rows, i);
            const char*         pd = csilk_json_get_string(r, "price_date");
            price_t             pv = db_get_price(r, "price", asset_cur);
            price_t             ppv = db_get_price(r, "prev_price", asset_cur);
            if (!pd || strlen(pd) < 10 || !decimal_is_positive(pv.unit_price)) {
                continue;
            }
            /* 校验：相邻价格点单日涨跌幅不能超过阈值，防止历史错误数据污染后续收益重算 */
            double cur_val = price_to_double(pv);
            if (has_prev_price && prev_price_val > 0.0) {
                double change = (cur_val - prev_price_val) / prev_price_val;
                if (change < -MF_BACKFILL_PRICE_JUMP_MAX || change > MF_BACKFILL_PRICE_JUMP_MAX) {
                    continue; /* 跳过异常价格点，不参与 daily_pnl 重算 */
                }
            }
            prev_price_val = cur_val;
            has_prev_price = true;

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
    if (db_tx_scope_begin((csilk_db_pool_t*)pool, "mf_rebuild_daily_pnl", &scope) != 0) {
        free(rows);
        return -1;
    }

    if (portfolio_repo_delete_daily_pnl_from(pool, user_id, asset_id, from_date) != 0) {
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
        free(rows);
        return -1;
    }

    for (size_t i = 0; i < row_count; i++) {
        if (persist_daily_pnl_row(pool, user_id, ledger_id, asset_id, asset_cur, &rows[i]) != 0) {
            db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
            free(rows);
            return -1;
        }
    }

    if (db_tx_scope_commit((csilk_db_pool_t*)pool, &scope) != 0) {
        db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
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
portfolio_usecase_get_daily_pnl_history(void*                        db_pool,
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
