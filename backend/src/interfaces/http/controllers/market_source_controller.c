#include "interfaces/http/controllers/market_source_controller.h"
#include "application/market/source_usecases.h"
#include "application/auth/usecases.h"
#include "common/response.h"
#include "common/ctx.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <string.h>
#include <time.h>

void
api_market_source_list_prefs(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        respond_error(c, 1001, "Unauthorized");
        return;
    }

    mf_market_source_pref_t prefs[32];
    int count = market_source_usecase_list_prefs(db_get_pool(), user_id, prefs, 32);

    csilk_json_t* arr = csilk_json_array();
    for (int i = 0; i < count; i++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_number(item, "id", (double)prefs[i].id);
        csilk_json_add_string(item, "source_type", prefs[i].source_type);
        csilk_json_add_string(item, "driver_name", prefs[i].driver_name);
        csilk_json_add_int(item, "priority", prefs[i].priority);
        csilk_json_add_bool(item, "enabled", prefs[i].enabled);
        csilk_json_add_string(item, "config_json", prefs[i].config_json);
        csilk_json_array_append(arr, item);
    }
    respond_ok(c, arr);
}

void
api_market_source_upsert_pref(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        respond_error(c, 1001, "Unauthorized");
        return;
    }

    const char* body = csilk_ctx_get_body_str(c);
    if (!body || !body[0]) {
        respond_bad_request(c, "请求体为空");
        return;
    }

    csilk_json_t* req = csilk_json_parse(body);
    if (!req) {
        respond_bad_request(c, "JSON 解析失败");
        return;
    }

    market_source_pref_cmd_t cmd = {0};
    cmd.user_id = user_id;

    const char* st = csilk_json_get_string(req, "source_type");
    const char* dn = csilk_json_get_string(req, "driver_name");
    const char* cfg = csilk_json_get_string(req, "config_json");

    if (!st || !st[0] || !dn || !dn[0]) {
        csilk_json_free(req);
        respond_bad_request(c, "source_type 和 driver_name 为必填项");
        return;
    }

    strncpy(cmd.source_type, st, sizeof(cmd.source_type) - 1);
    strncpy(cmd.driver_name, dn, sizeof(cmd.driver_name) - 1);
    cmd.priority = (int)csilk_json_as_int64(csilk_json_get(req, "priority"), 0);
    cmd.enabled = csilk_json_as_bool(csilk_json_get(req, "enabled"), true) ? 1 : 0;
    if (cfg && cfg[0]) {
        strncpy(cmd.config_json, cfg, sizeof(cmd.config_json) - 1);
    }

    csilk_json_free(req);

    int rc = market_source_usecase_upsert_pref(db_get_pool(), &cmd);
    if (rc == 0) {
        respond_ok(c, NULL);
    } else {
        respond_error(c, 1002, "保存行情源偏好失败");
    }
}

void
api_market_source_delete_pref(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        respond_error(c, 1001, "Unauthorized");
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    int64_t pref_id = parse_query_int_strict(id_str, -1);
    if (pref_id <= 0) {
        respond_bad_request(c, "无效的 id");
        return;
    }

    int rc = market_source_usecase_delete_pref(db_get_pool(), user_id, pref_id);
    if (rc == 0) {
        respond_ok(c, NULL);
    } else {
        respond_error(c, 1002, "删除行情源偏好失败");
    }
}

void
api_market_source_health(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        respond_error(c, 1001, "Unauthorized");
        return;
    }

    const char* driver = csilk_ctx_get_query(c, "driver");
    const char* days_str = csilk_ctx_get_query(c, "days");
    int days = 7;
    if (days_str && days_str[0]) {
        int d = atoi(days_str);
        if (d > 0 && d <= 90) {
            days = d;
        }
    }

    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    char end_date[16], start_date[16];
    strftime(end_date, sizeof(end_date), "%Y-%m-%d", &tm_now);
    time_t start_ts = now - (time_t)days * 86400;
    struct tm tm_start;
    localtime_r(&start_ts, &tm_start);
    strftime(start_date, sizeof(start_date), "%Y-%m-%d", &tm_start);

    mf_market_source_health_t rows[128];
    int count = market_source_usecase_list_health(db_get_pool(), driver, start_date, end_date,
                                                  rows, 128);

    csilk_json_t* arr = csilk_json_array();
    for (int i = 0; i < count; i++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "driver_name", rows[i].driver_name);
        csilk_json_add_string(item, "stat_date", rows[i].stat_date);
        csilk_json_add_int(item, "total_calls", rows[i].total_calls);
        csilk_json_add_int(item, "success_calls", rows[i].success_calls);
        csilk_json_add_int(item, "avg_latency_ms", rows[i].avg_latency_ms);
        double rate = rows[i].total_calls > 0
                          ? (double)rows[i].success_calls / (double)rows[i].total_calls * 100.0
                          : 0.0;
        csilk_json_add_number(item, "success_rate", rate);
        csilk_json_array_append(arr, item);
    }
    respond_ok(c, arr);
}

void
api_market_source_drivers(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        respond_error(c, 1001, "Unauthorized");
        return;
    }

    csilk_json_t* arr = csilk_json_array();

    struct {
        const char* name;
        const char* source_type;
        const char* description;
    } drivers[] = {
        {"eastmoney",    "fund_cn",     "东方财富 (A股/场内基金/商品/黄金)"},
        {"tencent",      "stock_cn",    "腾讯行情 (中港股票)"},
        {"crypto",       "crypto",      "Binance/OKX (主流加密货币)"},
        {"coingecko",    "coingecko",   "CoinGecko (全币种加密货币)"},
        {"yahoo",        "yahoo",       "Yahoo Finance (美股/外汇/全球指数)"},
    };

    for (size_t i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "name", drivers[i].name);
        csilk_json_add_string(item, "source_type", drivers[i].source_type);
        csilk_json_add_string(item, "description", drivers[i].description);
        csilk_json_array_append(arr, item);
    }

    respond_ok(c, arr);
}

void
register_market_source_routes(void* app)
{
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
