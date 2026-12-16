#include "interfaces/http/controllers/holding_import_controller.h"
#include "application/import_export/holding_import_usecases.h"
#include "application/task/async_task_manager.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include "services/ai/model/vision_structured.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
api_holding_import_scan(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body || !csilk_json_is_object(body)) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "请求体必须为 JSON 对象");
        return;
    }

    const csilk_json_t* imgs_arr = csilk_json_get(body, "images");
    if (!imgs_arr || !csilk_json_is_array(imgs_arr)) {
        csilk_json_free(body);
        respond_bad_request(c, "images 必须为图片 Data URL 数组");
        return;
    }

    size_t img_cnt = csilk_json_array_size(imgs_arr);
    if (img_cnt == 0 || img_cnt > AI_VISION_STRUCTURED_MAX_IMAGES) {
        csilk_json_free(body);
        respond_bad_request(c, "请提供 1~5 张持仓截图");
        return;
    }

    const char* imgs[AI_VISION_STRUCTURED_MAX_IMAGES] = {0};
    for (size_t i = 0; i < img_cnt; i++) {
        const csilk_json_t* item = csilk_json_array_get(imgs_arr, i);
        const char*         s = csilk_json_is_string(item) ? csilk_json_string_value(item) : NULL;
        if (!s || !s[0]) {
            csilk_json_free(body);
            respond_bad_request(c, "images 数组元素必须为非空字符串");
            return;
        }
        imgs[i] = s;
    }

    const csilk_json_t* body_lid_node = csilk_json_get(body, "ledger_id");
    if (body_lid_node) {
        int64_t body_lid = db_get_int(body, "ledger_id");
        if (body_lid > 0 && body_lid != ledger_id) {
            csilk_json_free(body);
            respond_forbidden(c, "Forbidden: 请求账本与当前账本上下文不匹配");
            return;
        }
    }

    int64_t account_id = db_get_int(body, "account_id");
    holding_import_scan_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .account_id = account_id,
        .platform_hint = csilk_json_get_string(body, "platform_hint"),
        .model_override = csilk_json_get_string(body, "model"),
        .provider_override = csilk_json_get_string(body, "provider"),
        .images = imgs,
        .image_count = img_cnt,
    };

    int     err_code = 0;
    char    err_buf[256] = {0};
    bool    dedup = false;
    int64_t task_id = holding_import_usecase_scan_submit(
        db_get_pool(), &cmd, &err_code, err_buf, sizeof(err_buf), &dedup);
    csilk_json_free(body);

    if (task_id <= 0) {
        if (err_code == 1004) {
            respond_forbidden(c, err_buf[0] ? err_buf : "Forbidden");
        } else if (err_code == 1002 || err_code == 1003) {
            respond_error(c, err_code, err_buf[0] ? err_buf : "参数错误");
        } else {
            respond_error(c, 500, err_buf[0] ? err_buf : "提交持仓截图识别任务失败");
        }
        return;
    }

    mf_async_task_respond_submitted(c, task_id, "holding_screenshot_scan", dedup, NULL);
}

void
api_holding_import_commit(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body || !csilk_json_is_object(body)) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "请求体必须为 JSON 对象");
        return;
    }

    holding_import_commit_result_t res;
    int rc = holding_import_usecase_commit(db_get_pool(), user_id, ledger_id, body, &res);
    csilk_json_free(body);

    if (rc != 0) {
        respond_error(
            c, res.code ? res.code : 1002, res.message[0] ? res.message : "提交持仓校准失败");
        return;
    }

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_int(data, "created", res.created);
    csilk_json_add_int(data, "reconciled", res.reconciled);
    csilk_json_add_int(data, "updated_cash", res.updated_cash);
    csilk_json_add_int(data, "skipped", res.skipped);
    csilk_json_t* ids = csilk_json_array();
    for (size_t i = 0; i < res.asset_id_count; i++) {
        csilk_json_array_append(ids, csilk_json_number((double)res.asset_ids[i]));
    }
    csilk_json_add_array(data, "asset_ids", ids);
    respond_ok(c, data);
}

void
register_holding_import_routes(csilk_app_t* app)
{
    csilk_app_post_ext(app,
                       "/api/holdings/import/scan",
                       api_holding_import_scan,
                       NULL,
                       NULL,
                       "Scan holding screenshots",
                       "Upload 1-5 holding screenshots for AI extraction and portfolio diff");
    csilk_app_post_ext(app,
                       "/api/holdings/import/commit",
                       api_holding_import_commit,
                       NULL,
                       NULL,
                       "Commit holding reconcile",
                       "Atomically apply reconciled holdings into ledger");
}
