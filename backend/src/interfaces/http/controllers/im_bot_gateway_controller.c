/**
 * @file im_bot_gateway_controller.c
 * @brief 通用 IM 绑定网关托管 HTTP 接口 (/api/gateway/im/bindings/..., X-Gateway-Token 鉴权)
 */

#include "interfaces/http/controllers/im_bot_gateway_controller.h"

#include "application/ai/im_bot_confirm_usecases.h"
#include "application/ai/im_bot_gateway_usecases.h"
#include "application/task/async_task_manager.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include "middlewares/gateway_auth.h"

#include <csilk/csilk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
gw_platform_param(csilk_ctx_t* c, char* out, size_t sz)
{
    const char* p = csilk_ctx_get_param(c, "platform");
    if (p) {
        snprintf(out, sz, "%s", p);
    } else {
        out[0] = '\0';
    }
    if (im_bot_platform_is_valid(out)) {
        return 1;
    }
    out[0] = '\0';
    return 0;
}

static void
api_gateway_binding_bind(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    char plat[16] = {0};
    if (!gw_platform_param(c, plat, sizeof(plat))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   im_uid = body ? csilk_json_get_string(body, "im_user_id") : NULL;
    const char*   bind_tok = body ? csilk_json_get_string(body, "bind_token") : NULL;
    if (!im_uid || !im_uid[0] || !bind_tok || !bind_tok[0]) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "缺少 im_user_id 或 bind_token");
        return;
    }

    csilk_json_t* data = NULL;
    int           code = 0;
    char          err[256] = {0};
    int           rc = im_bot_gateway_bind(
        db_get_pool(), c, plat, im_uid, bind_tok, &data, &code, err, sizeof(err));
    csilk_json_free(body);
    if (rc != 0 || !data) {
        respond_error(c, code ? code : 500, err[0] ? err : "绑定失败");
        return;
    }
    respond_ok(c, data);
}

static void
api_gateway_binding_chat(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    char plat[16] = {0};
    if (!gw_platform_param(c, plat, sizeof(plat))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   im_uid = body ? csilk_json_get_string(body, "im_user_id") : NULL;
    const char*   msg = body ? csilk_json_get_string(body, "message") : NULL;
    const char*   img = body ? csilk_json_get_string(body, "image_data_uri") : NULL;
    if (!im_uid || !im_uid[0] || ((!msg || !msg[0]) && (!img || !img[0]))) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "缺少 im_user_id 或消息/图片内容");
        return;
    }

    csilk_json_t* sync_data = NULL;
    int64_t       task_id = 0, session_id = 0;
    bool          dedup = false;
    int           code = 0;
    char          err[256] = {0};
    int           rc = im_bot_gateway_chat_ext(db_get_pool(),
                                     plat,
                                     im_uid,
                                     msg,
                                     img,
                                     &sync_data,
                                     &task_id,
                                     &dedup,
                                     &session_id,
                                     &code,
                                     err,
                                     sizeof(err));
    csilk_json_free(body);
    if (rc != 0) {
        respond_error(c, code ? code : 500, err[0] ? err : "提交 IM 查询失败");
        return;
    }
    if (sync_data) {
        respond_ok(c, sync_data);
        return;
    }
    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_int(extra, "bound", 1);
    csilk_json_add_int(extra, "session_id", session_id);
    mf_async_task_respond_submitted(c, task_id, "im_chat", dedup, extra);
}

static void
api_gateway_binding_confirm(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    char plat[16] = {0};
    if (!gw_platform_param(c, plat, sizeof(plat))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   im_uid = body ? csilk_json_get_string(body, "im_user_id") : NULL;
    const char*   confirm_code = body ? csilk_json_get_string(body, "code") : NULL;
    if (!im_uid || !im_uid[0] || !confirm_code || !confirm_code[0]) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "缺少 im_user_id 或 code");
        return;
    }

    char* reply = NULL;
    int   code = 0;
    char  err[256] = {0};
    int   rc =
        im_bot_gateway_confirm(db_get_pool(), plat, im_uid, confirm_code, &reply, &code, err, sizeof(err));
    csilk_json_free(body);
    if (rc != 0) {
        respond_error(c, code ? code : 1004, err[0] ? err : "确认失败");
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "reply", reply ? reply : "");
    free(reply);
    respond_ok(c, data);
}

static void
api_gateway_binding_cancel(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    char plat[16] = {0};
    if (!gw_platform_param(c, plat, sizeof(plat))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   im_uid = body ? csilk_json_get_string(body, "im_user_id") : NULL;
    const char*   confirm_code = body ? csilk_json_get_string(body, "code") : NULL;
    if (!im_uid || !im_uid[0] || !confirm_code || !confirm_code[0]) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "缺少 im_user_id 或 code");
        return;
    }
    char code_copy[32] = {0};
    snprintf(code_copy, sizeof(code_copy), "%s", confirm_code);
    int  code = 0;
    char err[256] = {0};
    int  rc = im_bot_gateway_cancel(db_get_pool(), plat, im_uid, code_copy, &code, err, sizeof(err));
    csilk_json_free(body);
    if (rc != 0) {
        respond_error(c, code ? code : 1004, err[0] ? err : "取消失败");
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "code", code_copy);
    csilk_json_add_string(data, "status", "cancelled");
    respond_ok(c, data);
}

static void
api_gateway_binding_pending(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    char plat[16] = {0};
    if (!gw_platform_param(c, plat, sizeof(plat))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }
    const char* raw_uid = csilk_ctx_get_query(c, "im_user_id");
    if (!raw_uid || !raw_uid[0]) {
        respond_bad_request(c, "缺少 im_user_id");
        return;
    }
    char uid[256] = {0};
    snprintf(uid, sizeof(uid), "%s", raw_uid);

    csilk_json_t* list = NULL;
    int           code = 0;
    char          err[256] = {0};
    int           rc = im_bot_gateway_pending(db_get_pool(), plat, uid, &list, &code, err, sizeof(err));
    if (rc != 0) {
        respond_error(c, code ? code : 1004, err[0] ? err : "查询待确认列表失败");
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_object(data, "list", list ? list : csilk_json_array());
    respond_ok(c, data);
}

static void
api_gateway_binding_task(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t task_id = parse_query_int_strict(csilk_ctx_get_param(c, "id"), -1);
    if (task_id <= 0) {
        respond_bad_request(c, "无效的任务 ID");
        return;
    }
    const char* raw_plat = csilk_ctx_get_query(c, "platform");
    const char* raw_uid = csilk_ctx_get_query(c, "im_user_id");
    if (!im_bot_platform_is_valid(raw_plat) || !raw_uid || !raw_uid[0]) {
        respond_bad_request(c, "缺少合法的 platform 或 im_user_id");
        return;
    }
    int           code = 0;
    csilk_json_t* task = im_bot_gateway_task(db_get_pool(), raw_plat, raw_uid, task_id, &code);
    if (!task) {
        respond_error(c, code ? code : 1003, "任务不存在");
        return;
    }
    respond_ok(c, task);
}

void
register_im_bot_gateway_routes(csilk_app_t* app)
{
    if (!app) {
        return;
    }
    csilk_app_post(app, "/api/gateway/im/bindings/:platform/bind", api_gateway_binding_bind);
    csilk_app_post(app, "/api/gateway/im/bindings/:platform/chat", api_gateway_binding_chat);
    csilk_app_post(app, "/api/gateway/im/bindings/:platform/confirm", api_gateway_binding_confirm);
    csilk_app_post(app, "/api/gateway/im/bindings/:platform/cancel", api_gateway_binding_cancel);
    csilk_app_get(app, "/api/gateway/im/bindings/:platform/pending", api_gateway_binding_pending);
    csilk_app_get(app, "/api/gateway/im/bindings/tasks/:id", api_gateway_binding_task);
}
