#include "interfaces/http/controllers/market_controller.h"
#include "interfaces/http/controllers/market_controller_internal.h"
#include "application/market/usecases.h"
#include "application/task/async_task_manager.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include <stdio.h>

void
api_market_get_exchange_rates(csilk_ctx_t* c)
{
    csilk_json_t*           rates = NULL;
    market_usecase_result_t res = {0};
    market_usecase_get_exchange_rates(db_get_pool(), &rates, &res);
    respond_ok(c, rates);
}

static int
market_fx_sync_task_fn(csilk_db_pool_t*   pool,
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
    if (!market_controller_require_admin(c)) {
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
    const char* currency = csilk_ctx_get_query(c, "currency");
    const char* days_str = csilk_ctx_get_query(c, "days");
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
    const char*             category = csilk_ctx_get_query(c, "category");
    csilk_json_t*           data = NULL;
    market_usecase_result_t res = {0};

    int rc = market_usecase_get_indices(db_get_pool(), category, &data, &res);
    if (rc == 0 && res.code == 0) {
        respond_ok(c, data);
    } else {
        respond_error(c, res.code ? res.code : 500, res.message);
    }
}
