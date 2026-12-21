#include "interfaces/http/controllers/market_controller_internal.h"
#include "application/market/usecases.h"
#include "application/task/async_task_manager.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include <stdio.h>
#include <stdlib.h>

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
market_backfill_all_task_fn(csilk_db_pool_t*   pool,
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
market_backfill_single_task_fn(csilk_db_pool_t*   pool,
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

    const char* id_str = csilk_ctx_get_param(c, "asset_id");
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
