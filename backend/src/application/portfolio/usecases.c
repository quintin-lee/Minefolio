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

void
portfolio_internal_normalize_money_to_currency(void* pool, money_t* m, currency_t target_cur, const char* tx_date)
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

void
portfolio_internal_normalize_price_to_currency(void* pool, price_t* p, currency_t target_cur, const char* tx_date)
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

void
portfolio_internal_normalize_trade_event_currency(void* pool, mf_portfolio_trade_event_t* ev, currency_t asset_cur)
{
    if (!ev) {
        return;
    }
    portfolio_internal_normalize_money_to_currency(pool, &ev->amount, asset_cur, ev->tx_date);
    portfolio_internal_normalize_money_to_currency(pool, &ev->fee, asset_cur, ev->tx_date);
    portfolio_internal_normalize_price_to_currency(pool, &ev->price, asset_cur, ev->tx_date);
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
                    portfolio_internal_normalize_trade_event_currency(db_pool, &events[i], items[j].currency);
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
