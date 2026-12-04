#include "application/market/usecases.h"
#include "application/portfolio/usecases.h"
#include "application/task/async_task_manager.h"
#include "domain/market/entity.h"
#include "domain/market/repository.h"
#include "domain/market/rules.h"
#include "services/market/quote_engine.h"
#include "services/market/driver_mock.h"
#include "services/market/market_scheduler.h"
#include "services/market/exchange_rate_service.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "common/balance.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
get_today_str(char* out, size_t cap)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(out, cap, "%Y-%m-%d", &tm_now);
}

/* 历史价格回补时，单日价格涨跌幅异常阈值（超过此比例视为错误数据，予以跳过） */
#define MF_BACKFILL_PRICE_JUMP_MAX 0.50  /* 50% */

int
market_usecase_search(const search_market_cmd_t* cmd,
                      csilk_json_t**             out_list,
                      market_usecase_result_t*   out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!cmd || !cmd->keyword || !cmd->keyword[0] || !out_list) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少搜索关键词 keyword");
        return -1;
    }

    market_search_item_t items[30];
    int                  n = quote_engine_search(cmd->keyword, items, 30);

    csilk_json_t* arr = csilk_json_array();
    for (int i = 0; i < n; i++) {
        csilk_json_t* obj = csilk_json_object();
        csilk_json_add_string(obj, "symbol", items[i].symbol);
        csilk_json_add_string(obj, "name", items[i].name);
        csilk_json_add_string(obj, "source", items[i].source);
        csilk_json_add_string(obj, "market_desc", items[i].market_desc);
        csilk_json_add_number(obj, "current_price", items[i].current_price);
        csilk_json_add_string(obj, "currency", items[i].currency);
        csilk_json_array_append(arr, obj);
    }

    *out_list = arr;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_quote(const fetch_quote_cmd_t* cmd,
                     csilk_json_t**           out_quote,
                     market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!cmd || !cmd->symbol || !cmd->symbol[0] || !out_quote) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "缺少标的代码 symbol");
        return -1;
    }

    market_quote_t q;
    if (quote_engine_fetch_quote(cmd->symbol, cmd->source, &q) != 0) {
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "获取行情失败或标的不存在");
        return -1;
    }

    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_string(obj, "symbol", q.symbol);
    csilk_json_add_string(obj, "name", q.name);
    csilk_json_add_string(obj, "source", q.source);
    csilk_json_add_number(obj, "current_price", q.current_price);
    csilk_json_add_number(obj, "change_percent", q.change_percent);
    csilk_json_add_string(obj, "currency", q.currency);
    csilk_json_add_string(obj, "quote_time", q.quote_time);

    *out_quote = obj;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

static int
market_apply_quote_tx(void*                    pool,
                      int64_t                  user_id,
                      int64_t                  asset_id,
                      const market_quote_t*    q,
                      const char*              today,
                      double*                  out_new_nv,
                      market_usecase_result_t* out_res)
{
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    db_tx_scope_t    scope;
    if (db_tx_scope_begin(db_pool, "mf_market_sync_asset", &scope) != 0) {
        if (out_res) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
        }
        return -1;
    }

    /* Re-read asset currency/net_value/quantity inside tx scope so updates never use stale pre-HTTP state */
    csilk_json_t* fresh_rows = asset_get_raw(db_pool, user_id, asset_id);
    if (!fresh_rows || csilk_json_array_size(fresh_rows) == 0) {
        if (fresh_rows) {
            csilk_json_free(fresh_rows);
        }
        db_tx_scope_rollback(db_pool, &scope);
        if (out_res) {
            out_res->code = 1003;
            snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        }
        return -1;
    }

    const csilk_json_t* fresh = csilk_json_array_get(fresh_rows, 0);
    int64_t             ledger_id = db_get_int(fresh, "ledger_id");
    const char*         asset_cur_str = csilk_json_get_string(fresh, "currency");
    currency_t          asset_cur =
        currency_from_str((asset_cur_str && asset_cur_str[0]) ? asset_cur_str : "CNY");
    price_t    p_old = db_get_price(fresh, "net_value", asset_cur);
    quantity_t qty = db_get_quantity(fresh, "quantity");
    csilk_json_free(fresh_rows);

    const char* nav_date =
        (q->nav_date[0] != '\0' && strlen(q->nav_date) == 10) ? q->nav_date : today;

    currency_t quote_cur =
        currency_from_str(q->currency[0] ? q->currency : currency_code(&asset_cur));
    price_t p_quote;
    if (price_from_double(q->current_price, 8, quote_cur, &p_quote) != DECIMAL_OK) {
        db_tx_scope_rollback(db_pool, &scope);
        if (out_res) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "行情价格格式无效");
        }
        return -1;
    }

    price_t p_new = p_quote;
    if (!currency_equals(quote_cur, asset_cur)) {
        p_new = balance_convert_price_fx(p_quote, asset_cur, 0.0);
        if (!decimal_is_positive(p_new.unit_price)) {
            db_tx_scope_rollback(db_pool, &scope);
            if (out_res) {
                out_res->code = 1004;
                snprintf(out_res->message, sizeof(out_res->message), "行情币种换算失败");
            }
            return -1;
        }
        decimal_t rounded_unit;
        if (decimal_round(p_new.unit_price, 8, ROUND_HALF_UP, &rounded_unit) == DECIMAL_OK &&
            decimal_is_positive(rounded_unit)) {
            p_new.unit_price = rounded_unit;
        }
    }

    price_t p_prev = price_zero(asset_cur);
    if (q->prev_close > 0.0) {
        price_t p_prev_q;
        if (price_from_double(q->prev_close, 8, quote_cur, &p_prev_q) == DECIMAL_OK &&
            decimal_is_positive(p_prev_q.unit_price)) {
            if (currency_equals(quote_cur, asset_cur)) {
                p_prev = p_prev_q;
            } else {
                p_prev = balance_convert_price_fx(p_prev_q, asset_cur, 0.0);
                decimal_t rp;
                if (decimal_round(p_prev.unit_price, 8, ROUND_HALF_UP, &rp) == DECIMAL_OK &&
                    decimal_is_positive(rp)) {
                    p_prev.unit_price = rp;
                }
            }
        }
        if (q->prev_nav_date[0] != '\0' && strcmp(q->prev_nav_date, nav_date) < 0 &&
            decimal_is_positive(p_prev.unit_price)) {
            mf_market_repo_record_price_history_if_missing(
                pool, asset_id, q->prev_nav_date, p_prev, asset_cur, "quote_prev");
        }
    }
    if (!decimal_is_positive(p_prev.unit_price)) {
        mf_market_repo_get_prev_price(pool, asset_id, nav_date, &p_prev, NULL, 0);
    }

    /* 行情无 prev_nav_date（A股/加密货币常见）时，用上一交易日 bar 兜底：
     * 若 nav_date 前一天已有 bar（周五收盘等）则为 no-op（ON CONFLICT DO NOTHING，
     * 可安全重跑）；缺失时补一条 quote_prev bar，保证首日同步后持仓当日盈亏即有昨收基准 */
    if (q->prev_close > 0.0 && q->prev_nav_date[0] == '\0' &&
        decimal_is_positive(p_prev.unit_price)) {
        struct tm tmv = {0};
        int       y = 0, m = 0, d = 0;
        if (sscanf(nav_date, "%4d-%2d-%2d", &y, &m, &d) == 3) {
            tmv.tm_year = y - 1900;
            tmv.tm_mon = m - 1;
            tmv.tm_mday = d;
            time_t t0 = timegm(&tmv);
            if (t0 != (time_t)-1) {
                time_t    t_prev = t0 - 86400;
                struct tm tm_prev = {0};
                if (gmtime_r(&t_prev, &tm_prev) != NULL) {
                    char prev_day[16] = {0};
                    if (strftime(prev_day, sizeof(prev_day), "%Y-%m-%d", &tm_prev) > 0) {
                        mf_market_repo_record_price_history_if_missing(
                            pool, asset_id, prev_day, p_prev, asset_cur, "quote_prev");
                    }
                }
            }
        }
    }

    if (mf_market_repo_update_asset_quote(pool, user_id, asset_id, p_new) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        if (out_res) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "更新资产行情失败");
        }
        return -1;
    }

    if (mf_market_repo_record_price_history_ex(pool,
                                               asset_id,
                                               nav_date,
                                               p_new,
                                               p_prev,
                                               asset_cur,
                                               q->is_estimated,
                                               q->is_estimated ? "quote_est" : "quote") != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        if (out_res) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "记录价格历史失败");
        }
        return -1;
    }

    if (quantity_is_positive(qty)) {
        money_t delta;
        mf_market_rule_calc_sync_delta(p_old, p_new, qty, asset_cur, &delta);
        if (!money_is_zero(delta)) {
            int b_rc = balance_apply_delta_m(db_pool,
                                             asset_id,
                                             user_id,
                                             delta,
                                             "asset_market_sync",
                                             asset_id,
                                             "Market quote sync");
            if (b_rc != 0) {
                db_tx_scope_rollback(db_pool, &scope);
                if (out_res) {
                    out_res->code = (b_rc == -1) ? 1002 : 1004;
                    snprintf(out_res->message, sizeof(out_res->message), "更新资产余额失败");
                }
                return -1;
            }
        }
    }
    /* 当日清仓（qty==0）但今日盘中存在成交时仍需写入 holding_daily_pnl，故移出 qty>0 分支 */
    if (decimal_is_positive(p_prev.unit_price)) {
        quantity_t safe_qty = quantity_is_positive(qty) ? qty : quantity_zero();
        portfolio_usecase_record_asset_daily_pnl(db_pool,
                                                 user_id,
                                                 ledger_id,
                                                 asset_id,
                                                 nav_date,
                                                 safe_qty,
                                                 p_prev,
                                                 p_new,
                                                 asset_cur,
                                                 q->is_estimated);
    }

    const char* inv_date = strcmp(nav_date, today) < 0 ? nav_date : today;
    if (ledger_snapshot_invalidate_from(db_pool, user_id, asset_id, inv_date) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        if (out_res) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "失效账本快照失败");
        }
        return -1;
    }

    if (db_tx_scope_commit(db_pool, &scope) != 0) {
        db_tx_scope_rollback(db_pool, &scope);
        if (out_res) {
            out_res->code = 1004;
            snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
        }
        return -1;
    }

    if (out_new_nv) {
        *out_new_nv = price_to_double(p_new);
    }
    return 0;
}

static int backfill_single_asset_internal(void*                    pool,
                                          int64_t                  user_id,
                                          int64_t                  asset_id,
                                          const char*              start_date,
                                          const char*              end_date,
                                          int                      days,
                                          bool                     sync_fx,
                                          bool                     force_correct,
                                          int*                     out_bars_fetched,
                                          int*                     out_days_rebuilt,
                                          char                     out_symbol[64],
                                          char                     out_start[16],
                                          char                     out_end[16],
                                          market_usecase_result_t* out_res);

int
market_usecase_do_sync_user(void* pool, int64_t user_id, int* out_synced, int* out_failed)
{
    csilk_json_t* assets = asset_list_for_sync((csilk_db_pool_t*)pool, user_id);
    if (!assets) {
        if (out_synced) {
            *out_synced = 0;
        }
        if (out_failed) {
            *out_failed = 0;
        }
        return 0;
    }

    int  synced = 0;
    int  failed = 0;
    char today[32];
    get_today_str(today, sizeof(today));

    size_t count = csilk_json_array_size(assets);
    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* item = csilk_json_array_get(assets, i);
        int64_t             aid = db_get_int(item, "id");
        int64_t             uid = db_get_int(item, "user_id");
        const char*         symbol = csilk_json_get_string(item, "symbol");
        const char*         source = csilk_json_get_string(item, "quote_source");

        if (!symbol || !symbol[0]) {
            continue;
        }

        market_quote_t q;
        if (quote_engine_fetch_quote(symbol, source, &q) == 0 && q.current_price > 0) {
            if (market_apply_quote_tx(pool, uid, aid, &q, today, NULL, NULL) == 0) {
                synced++;
                if ((!market_mock_enabled() || getenv("MINEFOLIO_MARKET_MOCK_HISTORY") != NULL) &&
                    portfolio_repo_count_asset_daily_pnl(pool, uid, aid) < 2) {
                    backfill_single_asset_internal(
                        pool, uid, aid, NULL, NULL, 365, false, false, NULL, NULL, NULL, NULL, NULL, NULL);
                }
            } else {
                failed++;
            }
        } else {
            failed++;
        }
    }

    csilk_json_free(assets);
    if (out_synced) {
        *out_synced = synced;
    }
    if (out_failed) {
        *out_failed = failed;
    }
    return 0;
}

int
market_usecase_sync_all(
    void* pool, int64_t user_id, int* out_synced, int* out_failed, market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0) {
        out_res->code = 1001;
        snprintf(out_res->message, sizeof(out_res->message), "未授权");
        return -1;
    }

    /* 1. Refresh global exchange rates & global market indices */
    exchange_rate_refresh_all();
    quote_engine_force_sync_indices_to_db(pool);

    /* 2. Sync user assets */
    int synced = 0, failed = 0;
    market_usecase_do_sync_user(pool, user_id, &synced, &failed);

    if (out_synced) {
        *out_synced = synced;
    }
    if (out_failed) {
        *out_failed = failed;
    }
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

static int
market_load_syncable_asset(void*                    pool,
                           int64_t                  user_id,
                           int64_t                  asset_id,
                           csilk_json_t**           out_asset_rows,
                           market_usecase_result_t* out_res)
{
    if (out_asset_rows) {
        *out_asset_rows = NULL;
    }
    if (!pool || user_id <= 0 || asset_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    csilk_json_t* asset_rows = asset_get_raw((csilk_db_pool_t*)pool, user_id, asset_id);
    if (!asset_rows || csilk_json_array_size(asset_rows) == 0) {
        if (asset_rows) {
            csilk_json_free(asset_rows);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        return -1;
    }

    const csilk_json_t* item = csilk_json_array_get(asset_rows, 0);
    const char*         symbol = csilk_json_get_string(item, "symbol");
    if (!symbol || !symbol[0]) {
        csilk_json_free(asset_rows);
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "该资产未绑定标的代码");
        return -1;
    }

    if (out_asset_rows) {
        *out_asset_rows = asset_rows;
    } else {
        csilk_json_free(asset_rows);
    }
    return 0;
}

int
market_usecase_validate_sync_single(void*                    pool,
                                    int64_t                  user_id,
                                    int64_t                  asset_id,
                                    market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    return market_load_syncable_asset(pool, user_id, asset_id, NULL, out_res);
}

int
market_usecase_sync_single(void*                    pool,
                           int64_t                  user_id,
                           int64_t                  asset_id,
                           csilk_json_t**           out_res_data,
                           market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_res_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    csilk_json_t* asset_rows = NULL;
    if (market_load_syncable_asset(pool, user_id, asset_id, &asset_rows, out_res) != 0) {
        return -1;
    }

    const csilk_json_t* item = csilk_json_array_get(asset_rows, 0);
    const char*         symbol = csilk_json_get_string(item, "symbol");
    const char*         source = csilk_json_get_string(item, "quote_source");

    market_quote_t q;
    int            fetch_rc = quote_engine_fetch_quote(symbol, source, &q);
    csilk_json_free(asset_rows);
    if (fetch_rc != 0 || q.current_price <= 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "同步行情数据失败");
        return -1;
    }

    char today[32];
    get_today_str(today, sizeof(today));

    double new_nv = 0.0;
    if (market_apply_quote_tx(pool, user_id, asset_id, &q, today, &new_nv, out_res) != 0) {
        return -1;
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_string(res, "symbol", q.symbol);
    csilk_json_add_string(res, "name", q.name);
    csilk_json_add_number(res, "net_value", new_nv);
    csilk_json_add_number(res, "prev_close", q.prev_close);
    csilk_json_add_string(res, "nav_date", q.nav_date[0] ? q.nav_date : today);
    csilk_json_add_bool(res, "is_estimated", q.is_estimated);
    csilk_json_add_number(res, "change_percent", q.change_percent);
    csilk_json_add_string(res, "quote_time", q.quote_time);

    *out_res_data = res;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_price_history(void*                    pool,
                             int64_t                  user_id,
                             int64_t                  asset_id,
                             int                      limit,
                             csilk_json_t**           out_rows,
                             market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || asset_id <= 0 || !out_rows) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    if (limit <= 0) {
        limit = 90;
    }
    csilk_json_t* rows = mf_market_repo_price_history_list(pool, user_id, asset_id, limit);
    *out_rows = rows ? rows : csilk_json_array();
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_get_settings(csilk_json_t** out_settings, market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_settings) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    bool auto_sync = true;
    int  interval_min = 30;
    char sync_mode[32] = "trading_hours";
    market_scheduler_get_config(&auto_sync, &interval_min, sync_mode, sizeof(sync_mode));

    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_string(obj, "market_proxy", quote_engine_get_proxy());
    csilk_json_add_bool(obj, "market_auto_sync", auto_sync);
    csilk_json_add_number(obj, "market_sync_interval_min", interval_min);
    csilk_json_add_string(obj, "market_sync_mode", sync_mode);

    *out_settings = obj;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_update_settings(const update_market_settings_cmd_t* cmd,
                               market_usecase_result_t*            out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!cmd) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    if (cmd->market_proxy) {
        quote_engine_set_proxy(cmd->market_proxy);
    }

    bool auto_sync = true;
    int  interval_min = 30;
    char sync_mode[32] = "trading_hours";
    market_scheduler_get_config(&auto_sync, &interval_min, sync_mode, sizeof(sync_mode));

    if (cmd->has_auto_sync) {
        auto_sync = cmd->market_auto_sync;
    }
    if (cmd->has_interval && cmd->market_sync_interval_min >= 1) {
        interval_min = cmd->market_sync_interval_min;
    }
    if (cmd->market_sync_mode && cmd->market_sync_mode[0]) {
        strncpy(sync_mode, cmd->market_sync_mode, sizeof(sync_mode) - 1);
        sync_mode[sizeof(sync_mode) - 1] = '\0';
    }

    market_scheduler_set_config(auto_sync, interval_min, sync_mode);
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_test_proxy(const char*              proxy,
                          csilk_json_t**           out_data,
                          market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    char msg[256];
    int  latency_ms = 0;
    int  res = quote_engine_test_connection(proxy, msg, sizeof(msg), &latency_ms);

    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_bool(obj, "success", res == 0);
    csilk_json_add_string(obj, "message", msg);
    csilk_json_add_number(obj, "latency_ms", latency_ms);

    *out_data = obj;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_get_exchange_rates(void*                    pool,
                                  csilk_json_t**           out_rates,
                                  market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_rates) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    csilk_json_t* db_rates = pool ? mf_market_repo_get_all_exchange_rates(pool) : NULL;
    if (db_rates) {
        *out_rates = db_rates;
    } else {
        *out_rates = exchange_rate_list_all();
    }
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_sync_exchange_rates(csilk_json_t** out_rates, market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_rates) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    exchange_rate_refresh_all();

    *out_rates = exchange_rate_list_all();
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_update_exchange_rate(void*                             pool,
                                    const update_exchange_rate_cmd_t* cmd,
                                    market_usecase_result_t*          out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || !cmd || !cmd->currency || !cmd->currency[0]) {
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "币种 (currency) 和汇率 (rate > 0) 不能为空");
        return -1;
    }
    decimal_t rate_d = decimal_zero();
    mf_parse_decimal_str_or_double(cmd->rate_str, cmd->rate, 6, &rate_d);
    if (!decimal_is_positive(rate_d)) {
        out_res->code = 1002;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "币种 (currency) 和汇率 (rate > 0) 不能为空");
        return -1;
    }

    char rate_str[64];
    decimal_to_string_fixed(rate_d, 6, rate_str, sizeof(rate_str));
    int history_rc = exchange_rate_set_decimal(cmd->currency, rate_d);
    int override_rc = mf_market_repo_save_exchange_rate_str(pool, cmd->currency, rate_str);
    if (history_rc != 0 || override_rc != 0) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "保存汇率失败");
        return -1;
    }

    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_get_fx_history(const char*              currency,
                              int                      days,
                              csilk_json_t**           out_history,
                              market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_history) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    if (days <= 0) {
        days = 30;
    }
    *out_history = exchange_rate_history_list(currency ? currency : "USD", days);
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_get_indices(void*                    pool,
                           const char*              category,
                           csilk_json_t**           out_data,
                           market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "输出参数无效");
        return -1;
    }

    csilk_json_t* db_rows = pool ? mf_market_repo_get_indices(pool, category) : NULL;

    market_clock_item_t clocks[8];
    int                 clock_count = 0;
    time_t              t_now = time(NULL);
    quote_engine_calc_market_clocks(t_now, clocks, 8, &clock_count);

    csilk_json_t* root = csilk_json_object();
    char          updated_at_str[32];
    struct tm     tm_now;
    localtime_r(&t_now, &tm_now);
    strftime(updated_at_str, sizeof(updated_at_str), "%Y-%m-%d %H:%M:%S", &tm_now);

    /* 序列化 market_clocks */
    csilk_json_t* clocks_arr = csilk_json_array();
    for (int i = 0; i < clock_count; i++) {
        csilk_json_t* c_obj = csilk_json_object();
        csilk_json_add_string(c_obj, "market", clocks[i].market);
        csilk_json_add_string(c_obj, "name", clocks[i].name);
        csilk_json_add_string(c_obj, "timezone", clocks[i].timezone);
        csilk_json_add_string(c_obj, "status", clocks[i].status);
        csilk_json_add_string(c_obj, "open_time", clocks[i].open_time);
        csilk_json_add_string(c_obj, "close_time", clocks[i].close_time);
        csilk_json_array_append(clocks_arr, c_obj);
    }
    csilk_json_add_array(root, "market_clocks", clocks_arr);

    if (db_rows && csilk_json_is_array(db_rows) && csilk_json_array_size(db_rows) > 0) {
        /* 100% 只读数据库，0 外部网络 IO；使用数据库真实同步时间 */
        const char* latest_ts = NULL;
        size_t      row_n = csilk_json_array_size(db_rows);
        for (size_t i = 0; i < row_n; i++) {
            csilk_json_t* r = csilk_json_array_get(db_rows, i);
            const char*   cand = csilk_json_get_string(r, "updated_at");
            if (!cand || !cand[0]) {
                cand = csilk_json_get_string(r, "quote_time");
            }
            if (cand && cand[0] && (!latest_ts || strcmp(cand, latest_ts) > 0)) {
                latest_ts = cand;
            }
        }
        csilk_json_add_string(
            root, "updated_at", (latest_ts && latest_ts[0]) ? latest_ts : updated_at_str);
        csilk_json_add_array(root, "indices", db_rows);
    } else {
        csilk_json_add_string(root, "updated_at", updated_at_str);
        if (db_rows) {
            csilk_json_free(db_rows);
        }
        /* 兜底（未初始化数据库连接池时回退至内存结构） */
        global_index_item_t indices[32];
        int                 count = 0;
        quote_engine_get_indices(category, indices, 32, &count, NULL, 0, NULL);
        csilk_json_t* indices_arr = csilk_json_array();
        for (int i = 0; i < count; i++) {
            csilk_json_t* item = csilk_json_object();
            csilk_json_add_string(item, "symbol", indices[i].symbol);
            csilk_json_add_string(item, "name", indices[i].name);
            csilk_json_add_string(item, "category", indices[i].category);
            csilk_json_add_string(item, "region_flag", indices[i].region_flag);
            csilk_json_add_number(item, "current_price", indices[i].current_price);
            csilk_json_add_number(item, "change_amount", indices[i].change_amount);
            csilk_json_add_number(item, "change_percent", indices[i].change_percent);
            csilk_json_add_number(item, "open_price", indices[i].open_price);
            csilk_json_add_number(item, "high_price", indices[i].high_price);
            csilk_json_add_number(item, "low_price", indices[i].low_price);
            csilk_json_add_number(item, "prev_close", indices[i].prev_close);
            csilk_json_add_string(item, "currency", indices[i].currency);
            csilk_json_add_string(item, "quote_time", indices[i].quote_time);

            csilk_json_t* spark_arr = csilk_json_array();
            for (int s = 0; s < indices[i].sparkline_count; s++) {
                csilk_json_array_append(spark_arr, csilk_json_number(indices[i].sparkline[s]));
            }
            csilk_json_add_array(item, "sparkline", spark_arr);
            csilk_json_array_append(indices_arr, item);
        }
        csilk_json_add_array(root, "indices", indices_arr);
    }

    *out_data = root;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

static void
shift_ymd(const char* ymd, int delta_days, char out[16])
{
    if (!out) {
        return;
    }
    out[0] = '\0';
    if (!ymd || strlen(ymd) < 10) {
        return;
    }
    struct tm t = {0};
    t.tm_year = atoi(ymd) - 1900;
    t.tm_mon = atoi(ymd + 5) - 1;
    t.tm_mday = atoi(ymd + 8) + delta_days;
    t.tm_isdst = -1;
    mktime(&t);
    strftime(out, 16, "%Y-%m-%d", &t);
}

int
market_usecase_validate_backfill_asset(void*                    pool,
                                       int64_t                  user_id,
                                       int64_t                  asset_id,
                                       market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || asset_id <= 0) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }
    csilk_json_t* asset_rows = asset_get_raw((csilk_db_pool_t*)pool, user_id, asset_id);
    if (!asset_rows || csilk_json_array_size(asset_rows) == 0) {
        if (asset_rows) {
            csilk_json_free(asset_rows);
        }
        out_res->code = 1003;
        snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        return -1;
    }
    csilk_json_free(asset_rows);
    return 0;
}

static int
backfill_single_asset_internal(void*                    pool,
                               int64_t                  user_id,
                               int64_t                  asset_id,
                               const char*              start_date,
                               const char*              end_date,
                               int                      days,
                               bool                     sync_fx,
                               bool                     force_correct,
                               int*                     out_bars_fetched,
                               int*                     out_days_rebuilt,
                               char                     out_symbol[64],
                               char                     out_start[16],
                               char                     out_end[16],
                               market_usecase_result_t* out_res)
{
    if (out_bars_fetched) {
        *out_bars_fetched = 0;
    }
    if (out_days_rebuilt) {
        *out_days_rebuilt = 0;
    }
    if (!pool || user_id <= 0 || asset_id <= 0) {
        if (out_res) {
            out_res->code = 1002;
            snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        }
        return -1;
    }

    csilk_json_t* asset_rows = asset_get_raw((csilk_db_pool_t*)pool, user_id, asset_id);
    if (!asset_rows || csilk_json_array_size(asset_rows) == 0) {
        if (asset_rows) {
            csilk_json_free(asset_rows);
        }
        if (out_res) {
            out_res->code = 1003;
            snprintf(out_res->message, sizeof(out_res->message), "资产不存在");
        }
        return -1;
    }

    const csilk_json_t* arow = csilk_json_array_get(asset_rows, 0);
    const char*         sym_p = csilk_json_get_string(arow, "symbol");
    const char*         src_p = csilk_json_get_string(arow, "quote_source");
    const char*         cur_p = csilk_json_get_string(arow, "currency");
    const char*         cre_p = csilk_json_get_string(arow, "created_at");
    currency_t          asset_cur = currency_from_str((cur_p && cur_p[0]) ? cur_p : "CNY");
    price_t             p_old = db_get_price(arow, "net_value", asset_cur);
    quantity_t          asset_qty = db_get_quantity(arow, "quantity");

    char sym[64] = {0};
    char qsrc[32] = {0};
    char created_ymd[16] = {0};
    if (sym_p) {
        snprintf(sym, sizeof(sym), "%s", sym_p);
    }
    if (src_p) {
        snprintf(qsrc, sizeof(qsrc), "%s", src_p);
    }
    mf_extract_ymd(cre_p, created_ymd);
    csilk_json_free(asset_rows);

    char eff_end[16] = {0};
    if (end_date && mf_extract_ymd(end_date, eff_end)) {
        /* use explicit end_date */
    } else {
        char today[32];
        get_today_str(today, sizeof(today));
        snprintf(eff_end, sizeof(eff_end), "%.10s", today);
    }

    char eff_start[16] = {0};
    if (start_date && mf_extract_ymd(start_date, eff_start)) {
        /* use explicit start_date */
    } else if (days > 0) {
        int clamped = days < 7 ? 7 : (days > 1095 ? 1095 : days);
        shift_ymd(eff_end, -(clamped - 1), eff_start);
    } else {
        char          earliest_tx[16] = {0};
        csilk_json_t* trades = portfolio_repo_get_asset_all_trades(pool, user_id, asset_id);
        if (trades && csilk_json_array_size(trades) > 0) {
            const char* td =
                csilk_json_get_string(csilk_json_array_get(trades, 0), "transaction_date");
            mf_extract_ymd(td, earliest_tx);
        }
        if (trades) {
            csilk_json_free(trades);
        }

        char min_bound[16];
        shift_ymd(eff_end, -1094, min_bound);
        if (earliest_tx[0]) {
            snprintf(eff_start,
                     sizeof(eff_start),
                     "%s",
                     strcmp(earliest_tx, min_bound) < 0 ? min_bound : earliest_tx);
        } else if (created_ymd[0]) {
            snprintf(eff_start,
                     sizeof(eff_start),
                     "%s",
                     strcmp(created_ymd, min_bound) < 0 ? min_bound : created_ymd);
        } else {
            shift_ymd(eff_end, -364, eff_start);
        }
    }

    if (strcmp(eff_start, eff_end) > 0) {
        snprintf(eff_start, sizeof(eff_start), "%s", eff_end);
    }

    char fetch_start[16];
    shift_ymd(eff_start, -14, fetch_start);

    if (out_symbol) {
        snprintf(out_symbol, 64, "%s", sym);
    }
    if (out_start) {
        snprintf(out_start, 16, "%s", eff_start);
    }
    if (out_end) {
        snprintf(out_end, 16, "%s", eff_end);
    }

    int  bars_fetched = 0;
    char prev_latest_date[16] = {0};
    portfolio_repo_get_asset_latest_price_date(pool, asset_id, prev_latest_date);
    char    latest_bar_date[16] = {0};
    price_t latest_bar_price = price_zero(asset_cur);
    if (sym[0] != '\0') {
        market_history_bar_t* bars = calloc(1200, sizeof(market_history_bar_t));
        if (!bars) {
            if (out_res) {
                out_res->code = 500;
                snprintf(out_res->message, sizeof(out_res->message), "内存不足");
            }
            return -1;
        }
        int cnt = 0;
        quote_engine_fetch_history(sym, qsrc, fetch_start, eff_end, bars, 1200, &cnt);

        if (sync_fx && !currency_equals(asset_cur, CURRENCY_CNY)) {
            exchange_rate_backfill_history((csilk_db_pool_t*)pool, asset_cur, fetch_start, eff_end);
        }

        if (cnt > 0) {
            db_tx_scope_t scope;
            if (db_tx_scope_begin((csilk_db_pool_t*)pool, "mf_market_backfill", &scope) != 0) {
                free(bars);
                if (out_res) {
                    out_res->code = 1004;
                    snprintf(out_res->message, sizeof(out_res->message), "数据库错误");
                }
                return -1;
            }

            /* 追踪前一条已写入的有效价格，用于单日涨跌幅异常校验 */
            char    prev_bar_date[16] = {0};
            price_t prev_bar_price = price_zero(asset_cur);
            bool    has_prev_bar = false;

            for (int i = 0; i < cnt; i++) {
                if (bars[i].close_price <= 0.0 || strlen(bars[i].date) < 10) {
                    continue;
                }
                /* 校验：单日价格涨跌幅不能超过阈值，防止错误历史数据写入 */
                double cur_val = bars[i].close_price;
                if (has_prev_bar && strcmp(bars[i].date, prev_bar_date) >= 0) {
                    double prev_val = price_to_double(prev_bar_price);
                    if (prev_val > 0.0) {
                        double change = (cur_val - prev_val) / prev_val;
                        if (change < -MF_BACKFILL_PRICE_JUMP_MAX ||
                            change > MF_BACKFILL_PRICE_JUMP_MAX) {
                            if (!force_correct) {
                                continue; /* 普通回补：跳过异常跳变的价格点 */
                            }
                            /* 强制校正模式：不跳过，以行情源数据为准覆盖已有错误记录 */
                        }
                    }
                }
                currency_t bcur = currency_from_str(
                    bars[i].currency[0] ? bars[i].currency : currency_code(&asset_cur));
                price_t p_new = price_zero(asset_cur);
                price_t p_prev = price_zero(asset_cur);
                price_from_double(bars[i].close_price, 8, asset_cur, &p_new);
                if (bars[i].prev_close > 0.0) {
                    price_from_double(bars[i].prev_close, 8, asset_cur, &p_prev);
                }
                if (!currency_equals(bcur, asset_cur)) {
                    decimal_t d_bar = decimal_zero();
                    decimal_t d_ast = decimal_zero();
                    decimal_t factor, prod, rounded;
                    if (exchange_rate_get_historical_or_latest_dec(
                            (csilk_db_pool_t*)pool, bcur, bars[i].date, &d_bar) == 0 &&
                        exchange_rate_get_historical_or_latest_dec(
                            (csilk_db_pool_t*)pool, asset_cur, bars[i].date, &d_ast) == 0 &&
                        decimal_is_positive(d_bar) && decimal_is_positive(d_ast) &&
                        decimal_div(d_bar, d_ast, 8, ROUND_HALF_UP, &factor) == DECIMAL_OK) {
                        if (decimal_mul(p_new.unit_price, factor, &prod) == DECIMAL_OK &&
                            decimal_round(prod, 8, ROUND_HALF_UP, &rounded) == DECIMAL_OK) {
                            p_new.unit_price = rounded;
                        }
                        if (decimal_is_positive(p_prev.unit_price) &&
                            decimal_mul(p_prev.unit_price, factor, &prod) == DECIMAL_OK &&
                            decimal_round(prod, 8, ROUND_HALF_UP, &rounded) == DECIMAL_OK) {
                            p_prev.unit_price = rounded;
                        }
                    }
                }
                if (mf_market_repo_record_price_history_ex(pool,
                                                           asset_id,
                                                           bars[i].date,
                                                           p_new,
                                                           p_prev,
                                                           asset_cur,
                                                           false,
                                                           "history_backfill") == 0) {
                    bars_fetched++;
                    if (!latest_bar_date[0] || strncmp(bars[i].date, latest_bar_date, 10) >= 0) {
                        snprintf(latest_bar_date, sizeof(latest_bar_date), "%.10s", bars[i].date);
                        latest_bar_price = p_new;
                    }
                    /* 更新前一条有效价格，用于后续涨跌幅异常校验 */
                    snprintf(prev_bar_date, sizeof(prev_bar_date), "%.10s", bars[i].date);
                    prev_bar_price = p_new;
                    has_prev_bar = true;
                }
            }

            if (db_tx_scope_commit((csilk_db_pool_t*)pool, &scope) != 0) {
                db_tx_scope_rollback((csilk_db_pool_t*)pool, &scope);
                free(bars);
                if (out_res) {
                    out_res->code = 1004;
                    snprintf(out_res->message, sizeof(out_res->message), "提交事务失败");
                }
                return -1;
            }
        }
        free(bars);
    }

    if (latest_bar_date[0] && decimal_is_positive(latest_bar_price.unit_price) &&
        (prev_latest_date[0] == '\0' || strcmp(latest_bar_date, prev_latest_date) > 0 ||
         !decimal_is_positive(p_old.unit_price))) {
        db_tx_scope_t nv_scope;
        if (db_tx_scope_begin((csilk_db_pool_t*)pool, "mf_backfill_align_nv", &nv_scope) == 0) {
            if (mf_market_repo_update_asset_quote(pool, user_id, asset_id, latest_bar_price) == 0 &&
                quantity_is_positive(asset_qty)) {
                money_t delta;
                mf_market_rule_calc_sync_delta(
                    p_old, latest_bar_price, asset_qty, asset_cur, &delta);
                if (!money_is_zero(delta)) {
                    balance_apply_delta_m((csilk_db_pool_t*)pool,
                                          asset_id,
                                          user_id,
                                          delta,
                                          "asset_market_sync",
                                          asset_id,
                                          "Historical backfill NAV sync");
                }
            }
            if (db_tx_scope_commit((csilk_db_pool_t*)pool, &nv_scope) != 0) {
                db_tx_scope_rollback((csilk_db_pool_t*)pool, &nv_scope);
            }
        }
    }

    int days_rebuilt = 0;
    if (portfolio_usecase_rebuild_asset_daily_pnl(
            pool, user_id, asset_id, eff_start, &days_rebuilt) != 0) {
        if (out_res) {
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "重算历史每日盈亏失败");
        }
        return -1;
    }

    if (out_bars_fetched) {
        *out_bars_fetched = bars_fetched;
    }
    if (out_days_rebuilt) {
        *out_days_rebuilt = days_rebuilt;
    }
    return 0;
}

int
market_usecase_backfill_asset_history(void*                    pool,
                                      int64_t                  user_id,
                                      int64_t                  asset_id,
                                      const char*              start_date,
                                      const char*              end_date,
                                      int                      days,
                                      bool                     force_correct,
                                      csilk_json_t**           out_data,
                                      market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!out_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    int  bars_fetched = 0;
    int  days_rebuilt = 0;
    char sym[64] = {0};
    char eff_start[16] = {0};
    char eff_end[16] = {0};
    if (backfill_single_asset_internal(pool,
                                       user_id,
                                       asset_id,
                                       start_date,
                                       end_date,
                                       days,
                                       true,
                                       force_correct,
                                       &bars_fetched,
                                       &days_rebuilt,
                                       sym,
                                       eff_start,
                                       eff_end,
                                       out_res) != 0) {
        return -1;
    }

    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_number(obj, "asset_id", (double)asset_id);
    csilk_json_add_string(obj, "symbol", sym);
    csilk_json_add_string(obj, "start_date", eff_start);
    csilk_json_add_string(obj, "end_date", eff_end);
    csilk_json_add_number(obj, "bars_fetched", bars_fetched);
    csilk_json_add_number(obj, "days_rebuilt", days_rebuilt);
    *out_data = obj;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

/* 强制校正已有历史价格数据：忽略涨跌幅异常限制，以行情源数据覆盖已有错误记录 */
int
market_usecase_correct_price_history(void*                    pool,
                                     int64_t                  user_id,
                                     int64_t                  asset_id,
                                     const char*              start_date,
                                     const char*              end_date,
                                     csilk_json_t**           out_data,
                                     market_usecase_result_t* out_res)
{
    /* days = 0 表示使用 start_date/end_date 范围；force_correct = true 强制覆盖已有错误数据 */
    return market_usecase_backfill_asset_history(
        pool, user_id, asset_id, start_date, end_date, 0, true, out_data, out_res);
}

int
market_usecase_backfill_all_history(void*                    pool,
                                    int64_t                  user_id,
                                    const char*              start_date,
                                    const char*              end_date,
                                    int                      days,
                                    int64_t                  task_id,
                                    csilk_json_t**           out_data,
                                    market_usecase_result_t* out_res)
{
    if (!out_res) {
        return -1;
    }
    memset(out_res, 0, sizeof(*out_res));
    if (!pool || user_id <= 0 || !out_data) {
        out_res->code = 1002;
        snprintf(out_res->message, sizeof(out_res->message), "参数错误");
        return -1;
    }

    csilk_json_t* assets = asset_list_for_backfill((csilk_db_pool_t*)pool, user_id);
    size_t        n = assets ? csilk_json_array_size(assets) : 0;

    /* 先对涉及的各外币批量回补一次历史汇率，避免对每个资产重复拉取 */
    char fx_seen[16][16];
    int  fx_seen_cnt = 0;
    char today[32];
    get_today_str(today, sizeof(today));
    char fx_end[16], fx_start[16];
    if (!end_date || !mf_extract_ymd(end_date, fx_end)) {
        snprintf(fx_end, sizeof(fx_end), "%.10s", today);
    }
    if (!start_date || !mf_extract_ymd(start_date, fx_start)) {
        shift_ymd(fx_end, days > 0 ? -(days < 1095 ? days : 1095) - 14 : -1100, fx_start);
    } else {
        char orig_start[16];
        snprintf(orig_start, sizeof(orig_start), "%s", fx_start);
        shift_ymd(orig_start, -14, fx_start);
    }

    for (size_t i = 0; i < n; i++) {
        const char* cur_s = csilk_json_get_string(csilk_json_array_get(assets, i), "currency");
        if (!cur_s || !cur_s[0] || strcasecmp(cur_s, "CNY") == 0 || strcasecmp(cur_s, "RMB") == 0) {
            continue;
        }
        bool seen = false;
        for (int j = 0; j < fx_seen_cnt; j++) {
            if (strcasecmp(fx_seen[j], cur_s) == 0) {
                seen = true;
                break;
            }
        }
        if (!seen && fx_seen_cnt < 16) {
            snprintf(fx_seen[fx_seen_cnt++], 16, "%s", cur_s);
            exchange_rate_backfill_history(
                (csilk_db_pool_t*)pool, currency_from_str(cur_s), fx_start, fx_end);
        }
    }

    int processed = 0;
    int failed = 0;
    int total_bars = 0;
    int total_days = 0;

    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* item = csilk_json_array_get(assets, i);
        int64_t             aid = db_get_int(item, "id");
        const char*         aname = csilk_json_get_string(item, "name");
        if (task_id > 0 && n > 0) {
            int pct = 15 + (int)(((i + 1) * 80) / n);
            if (pct > 95) {
                pct = 95;
            }
            char msg[160];
            snprintf(
                msg, sizeof(msg), "正在回补历史净值 (%zu/%zu): %s", i + 1, n, aname ? aname : "");
            mf_async_task_update_progress(pool, task_id, pct, msg);
        }

        int                     bf = 0, dr = 0;
        market_usecase_result_t sub_res = {0};
        if (backfill_single_asset_internal(pool,
                                           user_id,
                                           aid,
                                           start_date,
                                           end_date,
                                           days,
                                           false,
                                           false,
                                           &bf,
                                           &dr,
                                           NULL,
                                           NULL,
                                           NULL,
                                           &sub_res) == 0) {
            processed++;
            total_bars += bf;
            total_days += dr;
        } else {
            failed++;
        }
    }

    if (assets) {
        csilk_json_free(assets);
    }

    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_number(obj, "assets_processed", processed);
    csilk_json_add_number(obj, "assets_failed", failed);
    csilk_json_add_number(obj, "total_bars_fetched", total_bars);
    csilk_json_add_number(obj, "total_days_rebuilt", total_days);
    *out_data = obj;
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}
