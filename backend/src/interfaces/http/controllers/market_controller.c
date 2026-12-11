#include "interfaces/http/controllers/market_controller.h"
#include "interfaces/http/controllers/price_validation_controller.h"
#include "interfaces/http/controllers/market_source_controller.h"
#include "application/auth/usecases.h"
#include "application/market/usecases.h"
#include "application/task/async_task_manager.h"
#include "common/response.h"
#include "common/ctx.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
require_market_admin(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return 0;
    }
    if (!auth_usecase_is_instance_admin(db_get_pool(), user_id)) {
        respond_forbidden(c, "仅管理员可修改全局行情配置");
        return 0;
    }
    return 1;
}

void
api_market_search(csilk_ctx_t* c)
{
    search_market_cmd_t cmd = {
        .keyword = csilk_get_query(c, "keyword"),
    };

    csilk_json_t*           list = NULL;
    market_usecase_result_t res = {0};
    int                     rc = market_usecase_search(&cmd, &list, &res);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, list);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

void
api_market_quote(csilk_ctx_t* c)
{
    fetch_quote_cmd_t cmd = {
        .symbol = csilk_get_query(c, "symbol"),
        .source = csilk_get_query(c, "source"),
    };

    csilk_json_t*           quote = NULL;
    market_usecase_result_t res = {0};
    int                     rc = market_usecase_quote(&cmd, &quote, &res);

    if (rc == 0 && res.code == 0) {
        respond_ok(c, quote);
    } else {
        respond_error(c, res.code ? res.code : 1003, res.message);
    }
}

typedef struct {
    int64_t asset_id;
} market_sync_single_task_arg_t;

static int
market_sync_all_task_fn(void*   pool,
                        int64_t task_id,
                        int64_t user_id,
                        int64_t ledger_id,
                        void*   arg,
                        char**  out_result_json,
                        char*   err_buf,
                        size_t  err_cap)
{
    (void)ledger_id;
    (void)arg;
    mf_async_task_update_progress(pool, task_id, 15, "正在刷新汇率与全部持仓行情");

    int                     synced = 0, failed = 0;
    market_usecase_result_t res = {0};
    int                     rc = market_usecase_sync_all(pool, user_id, &synced, &failed, &res);
    if (rc == 0 && res.code == 0) {
        csilk_json_t* out = csilk_json_object();
        csilk_json_add_number(out, "synced_count", synced);
        csilk_json_add_number(out, "failed_count", failed);
        if (out_result_json) {
            *out_result_json = csilk_json_serialize(out, NULL);
        }
        csilk_json_free(out);
        return 0;
    }

    snprintf(err_buf, err_cap, "%s", res.message[0] ? res.message : "同步全部行情失败");
    return -1;
}

static int
market_sync_single_task_fn(void*   pool,
                           int64_t task_id,
                           int64_t user_id,
                           int64_t ledger_id,
                           void*   arg,
                           char**  out_result_json,
                           char*   err_buf,
                           size_t  err_cap)
{
    (void)ledger_id;
    market_sync_single_task_arg_t* targ = (market_sync_single_task_arg_t*)arg;
    if (!targ || targ->asset_id <= 0) {
        snprintf(err_buf, err_cap, "参数错误");
        return -1;
    }

    mf_async_task_update_progress(pool, task_id, 20, "正在拉取最新行情");

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    int rc = market_usecase_sync_single(pool, user_id, targ->asset_id, &data, &res);
    if (rc == 0 && res.code == 0 && data) {
        if (out_result_json) {
            *out_result_json = csilk_json_serialize(data, NULL);
        }
        csilk_json_free(data);
        return 0;
    }
    if (data) {
        csilk_json_free(data);
    }

    snprintf(err_buf, err_cap, "%s", res.message[0] ? res.message : "同步行情数据失败");
    return -1;
}

void
api_market_sync_all(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    bool    deduplicated = false;
    int64_t task_id = mf_async_task_submit(db_get_pool(),
                                           user_id,
                                           0,
                                           "market_sync_all",
                                           "market:sync:all",
                                           "正在排队同步全部行情",
                                           market_sync_all_task_fn,
                                           NULL,
                                           NULL,
                                           &deduplicated);
    if (task_id <= 0) {
        respond_error(c, 500, "提交异步行情同步任务失败");
        return;
    }

    mf_async_task_respond_submitted(c, task_id, "market_sync_all", deduplicated, NULL);
}

void
api_market_sync_single(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    const char* id_str = csilk_get_param(c, "asset_id");
    int64_t     aid = parse_query_int_strict(id_str, -1);
    if (aid <= 0) {
        respond_bad_request(c, "缺少或无效的 asset_id");
        return;
    }

    csilk_db_pool_t*        pool = db_get_pool();
    market_usecase_result_t res = {0};
    if (market_usecase_validate_sync_single(pool, user_id, aid, &res) != 0) {
        if (res.code == 1003) {
            respond_not_found(c);
        } else {
            respond_error(c, res.code ? res.code : 1002, res.message);
        }
        return;
    }

    market_sync_single_task_arg_t* arg = calloc(1, sizeof(*arg));
    if (!arg) {
        respond_error(c, 500, "内存不足");
        return;
    }
    arg->asset_id = aid;

    char dedupe_key[64];
    snprintf(dedupe_key, sizeof(dedupe_key), "market:sync:%lld", (long long)aid);

    bool    deduplicated = false;
    int64_t task_id = mf_async_task_submit(pool,
                                           user_id,
                                           0,
                                           "market_sync_single",
                                           dedupe_key,
                                           "正在排队同步资产行情",
                                           market_sync_single_task_fn,
                                           arg,
                                           free,
                                           &deduplicated);
    if (task_id <= 0) {
        respond_error(c, 500, "提交异步行情同步任务失败");
        return;
    }

    mf_async_task_respond_submitted(c, task_id, "market_sync_single", deduplicated, NULL);
}

void
api_market_price_history(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    const char* id_str = csilk_get_param(c, "asset_id");
    int64_t     aid = parse_query_int_strict(id_str, -1);
    if (aid <= 0) {
        respond_bad_request(c, "缺少或无效的 asset_id");
        return;
    }

    const char* lim_str = csilk_get_query(c, "limit");
    int         limit = (int)parse_query_int_strict(lim_str, 90);
    if (limit <= 0) {
        limit = 90;
    }

    csilk_json_t*           rows = NULL;
    market_usecase_result_t res = {0};
    market_usecase_price_history(db_get_pool(), user_id, aid, limit, &rows, &res);

    respond_ok(c, rows ? rows : csilk_json_array());
}

typedef struct {
    int64_t asset_id;
    char    start_date[16];
    char    end_date[16];
    int     days;
} market_backfill_task_arg_t;

static void
parse_backfill_body(csilk_ctx_t* c, market_backfill_task_arg_t* out)
{
    if (!out) {
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        return;
    }
    const char* sd = csilk_json_get_string(body, "start_date");
    const char* ed = csilk_json_get_string(body, "end_date");
    int         days = (int)db_get_int(body, "days");
    if (sd && sd[0]) {
        snprintf(out->start_date, sizeof(out->start_date), "%.15s", sd);
    }
    if (ed && ed[0]) {
        snprintf(out->end_date, sizeof(out->end_date), "%.15s", ed);
    }
    if (days > 0) {
        out->days = days;
    }
    csilk_json_free(body);
}

static int
market_backfill_all_task_fn(void*   pool,
                            int64_t task_id,
                            int64_t user_id,
                            int64_t ledger_id,
                            void*   arg,
                            char**  out_result_json,
                            char*   err_buf,
                            size_t  err_cap)
{
    (void)ledger_id;
    market_backfill_task_arg_t* targ = (market_backfill_task_arg_t*)arg;
    mf_async_task_update_progress(pool, task_id, 10, "正在回补全部持仓历史净值与每日盈亏");

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    int                     rc = market_usecase_backfill_all_history(pool,
                                                 user_id,
                                                 targ ? targ->start_date : NULL,
                                                 targ ? targ->end_date : NULL,
                                                 targ ? targ->days : 0,
                                                 task_id,
                                                 &data,
                                                 &res);
    if (rc == 0 && res.code == 0 && data) {
        if (out_result_json) {
            *out_result_json = csilk_json_serialize(data, NULL);
        }
        csilk_json_free(data);
        return 0;
    }
    if (data) {
        csilk_json_free(data);
    }
    snprintf(err_buf, err_cap, "%s", res.message[0] ? res.message : "回补历史净值失败");
    return -1;
}

static int
market_backfill_single_task_fn(void*   pool,
                               int64_t task_id,
                               int64_t user_id,
                               int64_t ledger_id,
                               void*   arg,
                               char**  out_result_json,
                               char*   err_buf,
                               size_t  err_cap)
{
    (void)ledger_id;
    market_backfill_task_arg_t* targ = (market_backfill_task_arg_t*)arg;
    if (!targ || targ->asset_id <= 0) {
        snprintf(err_buf, err_cap, "参数错误");
        return -1;
    }

    mf_async_task_update_progress(pool, task_id, 20, "正在拉取历史净值并重算每日盈亏");

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    int                     rc = market_usecase_backfill_asset_history(
        pool, user_id, targ->asset_id, targ->start_date, targ->end_date, targ->days, false,
        &data, &res);
    if (rc == 0 && res.code == 0 && data) {
        if (out_result_json) {
            *out_result_json = csilk_json_serialize(data, NULL);
        }
        csilk_json_free(data);
        return 0;
    }
    if (data) {
        csilk_json_free(data);
    }
    snprintf(err_buf, err_cap, "%s", res.message[0] ? res.message : "回补资产历史净值失败");
    return -1;
}

void
api_market_backfill_all(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    market_backfill_task_arg_t* arg = calloc(1, sizeof(*arg));
    if (!arg) {
        respond_error(c, 500, "内存不足");
        return;
    }
    parse_backfill_body(c, arg);

    bool    deduplicated = false;
    int64_t task_id = mf_async_task_submit(db_get_pool(),
                                           user_id,
                                           0,
                                           "market_backfill_all",
                                           "market:backfill:all",
                                           "正在排队回补全部持仓历史净值",
                                           market_backfill_all_task_fn,
                                           arg,
                                           free,
                                           &deduplicated);
    if (task_id <= 0) {
        respond_error(c, 500, "提交异步历史回补任务失败");
        return;
    }

    mf_async_task_respond_submitted(c, task_id, "market_backfill_all", deduplicated, NULL);
}

void
api_market_backfill_single(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    const char* id_str = csilk_get_param(c, "asset_id");
    int64_t     aid = parse_query_int_strict(id_str, -1);
    if (aid <= 0) {
        respond_bad_request(c, "缺少或无效的 asset_id");
        return;
    }

    csilk_db_pool_t*        pool = db_get_pool();
    market_usecase_result_t res = {0};
    if (market_usecase_validate_backfill_asset(pool, user_id, aid, &res) != 0) {
        if (res.code == 1003) {
            respond_not_found(c);
        } else {
            respond_error(c, res.code ? res.code : 1002, res.message);
        }
        return;
    }

    market_backfill_task_arg_t* arg = calloc(1, sizeof(*arg));
    if (!arg) {
        respond_error(c, 500, "内存不足");
        return;
    }
    arg->asset_id = aid;
    parse_backfill_body(c, arg);

    char dedupe_key[64];
    snprintf(dedupe_key, sizeof(dedupe_key), "market:backfill:%lld", (long long)aid);

    bool    deduplicated = false;
    int64_t task_id = mf_async_task_submit(pool,
                                           user_id,
                                           0,
                                           "market_backfill_single",
                                           dedupe_key,
                                           "正在排队回补资产历史净值",
                                           market_backfill_single_task_fn,
                                           arg,
                                           free,
                                           &deduplicated);
    if (task_id <= 0) {
        respond_error(c, 500, "提交异步历史回补任务失败");
        return;
    }

    mf_async_task_respond_submitted(c, task_id, "market_backfill_single", deduplicated, NULL);
}

void
api_market_get_settings(csilk_ctx_t* c)
{
    csilk_json_t*           obj = NULL;
    market_usecase_result_t res = {0};
    market_usecase_get_settings(&obj, &res);
    respond_ok(c, obj);
}

void
api_market_update_settings(csilk_ctx_t* c)
{
    if (!require_market_admin(c)) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "无效的 JSON 数据");
        return;
    }

    update_market_settings_cmd_t cmd = {
        .market_proxy = csilk_json_get_string(body, "market_proxy"),
        .has_auto_sync = csilk_json_get(body, "market_auto_sync") != NULL,
        .market_auto_sync = csilk_json_get_bool(body, "market_auto_sync"),
        .has_interval = csilk_json_get(body, "market_sync_interval_min") != NULL,
        .market_sync_interval_min = (int)db_get_int(body, "market_sync_interval_min"),
        .market_sync_mode = csilk_json_get_string(body, "market_sync_mode"),
    };

    market_usecase_result_t res = {0};
    int                     rc = market_usecase_update_settings(&cmd, &res);
    csilk_json_free(body);
    if (rc == 0 && res.code == 0) {
        respond_ok_null(c);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

void
api_market_test_proxy(csilk_ctx_t* c)
{
    if (!require_market_admin(c)) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    const char*   proxy = body ? csilk_json_get_string(body, "market_proxy") : NULL;

    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};
    market_usecase_test_proxy(proxy, &data, &res);

    if (body) {
        csilk_json_free(body);
    }
    respond_ok(c, data);
}

void
api_market_get_exchange_rates(csilk_ctx_t* c)
{
    csilk_json_t*           rates = NULL;
    market_usecase_result_t res = {0};
    market_usecase_get_exchange_rates(db_get_pool(), &rates, &res);
    respond_ok(c, rates);
}

static int
market_fx_sync_task_fn(void*   pool,
                       int64_t task_id,
                       int64_t user_id,
                       int64_t ledger_id,
                       void*   arg,
                       char**  out_result_json,
                       char*   err_buf,
                       size_t  err_cap)
{
    (void)user_id;
    (void)ledger_id;
    (void)arg;
    mf_async_task_update_progress(pool, task_id, 25, "正在同步全球法币汇率");

    csilk_json_t*           rates = NULL;
    market_usecase_result_t res = {0};
    int                     rc = market_usecase_sync_exchange_rates(&rates, &res);
    if (rc == 0 && res.code == 0) {
        if (rates) {
            if (out_result_json) {
                *out_result_json = csilk_json_serialize(rates, NULL);
            }
            csilk_json_free(rates);
        }
        return 0;
    }
    if (rates) {
        csilk_json_free(rates);
    }

    snprintf(err_buf, err_cap, "%s", res.message[0] ? res.message : "同步汇率失败");
    return -1;
}

void
api_market_sync_exchange_rates(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    bool    deduplicated = false;
    int64_t task_id = mf_async_task_submit(db_get_pool(),
                                           user_id,
                                           0,
                                           "market_fx_sync",
                                           "market:fx:sync",
                                           "正在排队同步实时汇率",
                                           market_fx_sync_task_fn,
                                           NULL,
                                           NULL,
                                           &deduplicated);
    if (task_id <= 0) {
        respond_error(c, 500, "提交异步汇率同步任务失败");
        return;
    }

    mf_async_task_respond_submitted(c, task_id, "market_fx_sync", deduplicated, NULL);
}

void
api_market_update_exchange_rate(csilk_ctx_t* c)
{
    if (!require_market_admin(c)) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "无效的 JSON 数据");
        return;
    }

    char                       rate_buf[64] = {0};
    update_exchange_rate_cmd_t cmd = {
        .currency = csilk_json_get_string(body, "currency"),
        .rate_str = db_get_decimal_str(body, "rate", rate_buf, sizeof(rate_buf)),
    };

    market_usecase_result_t res = {0};
    int                     rc = market_usecase_update_exchange_rate(db_get_pool(), &cmd, &res);
    csilk_json_free(body);

    if (rc == 0 && res.code == 0) {
        respond_ok_null(c);
    } else {
        respond_error(c, res.code ? res.code : 1002, res.message);
    }
}

void
api_market_get_fx_history(csilk_ctx_t* c)
{
    const char* currency = csilk_get_query(c, "currency");
    const char* days_str = csilk_get_query(c, "days");
    int64_t     days_val = 30;
    if (days_str && days_str[0]) {
        days_val = parse_query_int_strict(days_str, -1);
        if (days_val <= 0 || days_val > 365) {
            respond_bad_request(c, "Invalid days parameter (expected 1-365)");
            return;
        }
    }
    int days = (int)days_val;

    csilk_json_t*           list = NULL;
    market_usecase_result_t res = {0};
    market_usecase_get_fx_history(currency, days, &list, &res);
    respond_ok(c, list);
}

void
api_market_get_indices(csilk_ctx_t* c)
{
    const char*             category = csilk_get_query(c, "category");
    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};

    int rc = market_usecase_get_indices(db_get_pool(), category, &data, &res);
    if (rc == 0 && res.code == 0) {
        respond_ok(c, data);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message);
    }
}

void
register_market_routes(csilk_app_t* app)
{
    csilk_app_get_ext(app,
                      "/api/market/search",
                      api_market_search,
                      NULL,
                      NULL,
                      "Search market symbols",
                      "Search stocks, funds, and crypto");
    csilk_app_get_ext(app,
                      "/api/market/quote",
                      api_market_quote,
                      NULL,
                      NULL,
                      "Get market quote",
                      "Fetch single market quote");
    csilk_app_post_ext(app,
                       "/api/market/sync",
                       api_market_sync_all,
                       NULL,
                       NULL,
                       "Sync all asset quotes",
                       "Sync all market quotes for current user");
    csilk_app_post_ext(app,
                       "/api/market/sync/:asset_id",
                       api_market_sync_single,
                       NULL,
                       NULL,
                       "Sync single asset quote",
                       "Sync market quote for a single asset");
    csilk_app_get_ext(app,
                      "/api/market/history/:asset_id",
                      api_market_price_history,
                      NULL,
                      NULL,
                      "Get price history",
                      "Fetch historical price data for asset");
    csilk_app_post_ext(app,
                       "/api/market/history/backfill",
                       api_market_backfill_all,
                       NULL,
                       NULL,
                       "Backfill all historical quotes",
                       "Backfill historical prices and rebuild daily PnL for all holdings");
    csilk_app_post_ext(app,
                       "/api/market/history/:asset_id/backfill",
                       api_market_backfill_single,
                       NULL,
                       NULL,
                       "Backfill asset historical quotes",
                       "Backfill historical prices and rebuild daily PnL for one asset");
    csilk_app_post_ext(app,
                       "/api/market/history/:asset_id/correct",
                       api_market_correct_price_single,
                       NULL,
                       NULL,
                       "Correct asset historical prices",
                       "Force-correct historical prices from quote source and rebuild daily PnL");
    csilk_app_get_ext(app,
                      "/api/market/settings",
                      api_market_get_settings,
                      NULL,
                      NULL,
                      "Get market settings",
                      "Get market proxy and sync settings");
    csilk_app_put_ext(app,
                      "/api/market/settings",
                      api_market_update_settings,
                      NULL,
                      NULL,
                      "Update market settings",
                      "Update market proxy and sync settings");
    csilk_app_post_ext(app,
                       "/api/market/test-proxy",
                       api_market_test_proxy,
                       NULL,
                       NULL,
                       "Test market connection",
                       "Test connectivity to market data providers");
    csilk_app_get_ext(app,
                      "/api/market/exchange-rates",
                      api_market_get_exchange_rates,
                      NULL,
                      NULL,
                      "Get exchange rates",
                      "Get real-time multi-currency exchange rates to CNY");
    csilk_app_post_ext(app,
                       "/api/market/exchange-rates/sync",
                       api_market_sync_exchange_rates,
                       NULL,
                       NULL,
                       "Sync exchange rates",
                       "Trigger immediate real-time synchronization of exchange rates");
    csilk_app_post_ext(app,
                       "/api/market/exchange-rates",
                       api_market_update_exchange_rate,
                       NULL,
                       NULL,
                       "Update exchange rate",
                       "Update currency exchange rate to CNY");
    csilk_app_get_ext(app,
                      "/api/market/fx-rates",
                      api_market_get_exchange_rates,
                      NULL,
                      NULL,
                      "Get FX rates",
                      "Get FX rates alias");
    csilk_app_post_ext(app,
                       "/api/market/fx-rates/sync",
                       api_market_sync_exchange_rates,
                       NULL,
                       NULL,
                       "Sync FX rates",
                       "Trigger immediate real-time synchronization of FX rates alias");
    csilk_app_post_ext(app,
                       "/api/market/fx-rates",
                       api_market_update_exchange_rate,
                       NULL,
                       NULL,
                       "Update FX rate",
                       "Update FX rate alias");
    csilk_app_get_ext(app,
                      "/api/market/fx-history",
                      api_market_get_fx_history,
                      NULL,
                      NULL,
                      "Get FX historical trend",
                      "Fetch historical exchange rate snapshots");
    csilk_app_get_ext(app,
                      "/api/market/indices",
                      api_market_get_indices,
                      NULL,
                      NULL,
                      "Get global indices",
                      "Get real-time global market indices and trading clocks");

    /* Market source management routes */
    csilk_app_get_ext(app,
                      "/api/market/sources",
                      api_market_source_drivers,
                      NULL,
                      NULL,
                      "List available market drivers",
                      "List all available market data source drivers");
    csilk_app_get_ext(app,
                      "/api/market/sources/prefs",
                      api_market_source_list_prefs,
                      NULL,
                      NULL,
                      "List source preferences",
                      "List user market source preferences");
    csilk_app_post_ext(app,
                       "/api/market/sources/prefs",
                       api_market_source_upsert_pref,
                       NULL,
                       NULL,
                       "Upsert source preference",
                       "Create or update market source preference");
    csilk_app_delete_ext(app,
                         "/api/market/sources/prefs/:id",
                         api_market_source_delete_pref,
                         NULL,
                         NULL,
                         "Delete source preference",
                         "Delete a market source preference");
    csilk_app_get_ext(app,
                      "/api/market/sources/health",
                      api_market_source_health,
                      NULL,
                      NULL,
                      "Get source health stats",
                      "Get market source driver health statistics");
}
