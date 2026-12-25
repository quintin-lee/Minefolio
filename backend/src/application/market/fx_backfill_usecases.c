#include "application/account/usecases.h"
#include "application/market/usecases.h"
#include "application/market/internal.h"
#include "application/market/price_validation.h"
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
market_usecase_get_exchange_rates(csilk_db_pool_t*                    pool,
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

    csilk_db_pool_t* pool = db_get_pool();
    csilk_json_t*    db_rates = pool ? mf_market_repo_get_all_exchange_rates(pool) : NULL;
    *out_rates = db_rates ? db_rates : exchange_rate_list_all();
    out_res->code = 0;
    snprintf(out_res->message, sizeof(out_res->message), "ok");
    return 0;
}

int
market_usecase_update_exchange_rate(csilk_db_pool_t*                             pool,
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
    mf_parse_decimal_str(cmd->rate_str, &rate_d);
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
market_usecase_get_indices(csilk_db_pool_t*                    pool,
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
market_usecase_validate_backfill_asset(csilk_db_pool_t*                    pool,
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
    int64_t alid = 0, aaid = 0;
    asset_get_ledger_and_account(pool, asset_id, &alid, &aaid);
    if (aaid > 0 || alid > 0) {
        if (account_usecase_check_permission(
                pool, alid, user_id, aaid, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
            out_res->code = 1004;
            snprintf(
                out_res->message, sizeof(out_res->message), "Forbidden: 无权修改该资产行情数据");
            return -1;
        }
    }
    csilk_json_t* asset_rows = asset_get_raw(pool, user_id, asset_id);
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

int
market_usecase_backfill_asset_history(csilk_db_pool_t*                    pool,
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
    mf_price_backfill_opts_t opts = {.start_date = start_date,
                                     .end_date = end_date,
                                     .days = days,
                                     .sync_fx = true,
                                     .force_correct = force_correct};
    mf_price_backfill_result_t result = {0};
    if (mf_price_validation_backfill_asset(pool, user_id, asset_id, &opts, &result, out_res) != 0) {
        return -1;
    }
    bars_fetched = result.bars_fetched;
    days_rebuilt = result.days_rebuilt;
    snprintf(sym, sizeof(sym), "%s", result.symbol);
    snprintf(eff_start, sizeof(eff_start), "%s", result.start);
    snprintf(eff_end, sizeof(eff_end), "%s", result.end);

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

int
market_usecase_backfill_all_history(csilk_db_pool_t*                    pool,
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

    csilk_json_t* assets = asset_list_for_backfill(pool, user_id);
    size_t        n = assets ? csilk_json_array_size(assets) : 0;

    /* 先对涉及的各外币批量回补一次历史汇率，避免对每个资产重复拉取 */
    char fx_seen[16][16];
    int  fx_seen_cnt = 0;
    char today[32];
    market_internal_get_today_str(today, sizeof(today));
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
                pool, currency_from_str(cur_s), fx_start, fx_end);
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

        market_usecase_result_t sub_res = {0};
        mf_price_backfill_opts_t sub_opts = {.start_date = start_date,
                                             .end_date = end_date,
                                             .days = days,
                                             .sync_fx = false,
                                             .force_correct = false};
        mf_price_backfill_result_t sub_result = {0};
        if (mf_price_validation_backfill_asset(
                pool, user_id, aid, &sub_opts, &sub_result, &sub_res) == 0) {
            processed++;
            total_bars += sub_result.bars_fetched;
            total_days += sub_result.days_rebuilt;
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
