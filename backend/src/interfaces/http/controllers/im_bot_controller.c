/**
 * @file im_bot_controller.c
 * @brief IM 机器人 (QQ / 微信个人号) 只读查账 HTTP 接口层。
 */
#include "interfaces/http/controllers/im_bot_controller.h"
#include "interfaces/http/controllers/im_bot_gateway_controller.h"
#include "application/ai/im_bot_confirm_usecases.h"
#include "application/ai/im_bot_usecases.h"
#include "application/task/async_task_manager.h"
#include "services/ai/policy/confirmation.h"
#include "common/ctx.h"
#include "common/response.h"
#include "common/db.h"
#include <csilk/csilk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
im_platform_valid(const char* p)
{
    return im_bot_platform_is_valid(p) ? 1 : 0;
}

/**
 * @brief 取 platform 并复制到栈 (防止后续 csilk_bind_json 覆写 csilk 内部参数缓冲)。
 */
static int
im_platform_param_safe(csilk_ctx_t* c, char* out, size_t sz)
{
    const char* p = csilk_ctx_get_param(c, "platform");
    if (p) {
        snprintf(out, sz, "%s", p);
    }
    if (im_platform_valid(out)) {
        return 1;
    }
    out[0] = '\0';
    return 0;
}

static void
api_im_bindings_token(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    char* bind_token = im_bot_usecase_generate_bind_token(db_get_pool(), c, user_id);
    if (!bind_token) {
        respond_error(c, 500, "生成绑定码失败");
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "bind_token", bind_token);
    csilk_json_add_int(data, "ttl_sec", 300);
    free(bind_token);
    respond_ok(c, data);
}

static void
api_im_bindings_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t page = 1;
    int64_t page_size = 20;
    parse_page_params(c, &page, &page_size);

    int64_t       total = 0;
    csilk_json_t* list =
        im_bot_usecase_list_bindings_paged(db_get_pool(), user_id, page, page_size, &total);
    respond_page_ok(c, list ? list : csilk_json_array(), total, page, page_size);
}

static void
api_im_bindings_unbind(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   platform = csilk_json_get_string(body, "platform");
    const char*   im_user_id = csilk_json_get_string(body, "im_user_id");
    if (!im_platform_valid(platform) || !im_user_id || im_user_id[0] == 0) {
        csilk_json_free(body);
        respond_bad_request(c, "缺少合法的 platform 或 im_user_id");
        return;
    }
    im_bot_usecase_unbind(db_get_pool(), platform, im_user_id, user_id);
    csilk_json_free(body);
    respond_ok_null(c);
}

static void
api_im_bind(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    char platform_buf[16];
    if (!im_platform_param_safe(c, platform_buf, sizeof(platform_buf))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   im_user_id = csilk_json_get_string(body, "im_user_id");
    if (!im_user_id || im_user_id[0] == 0) {
        csilk_json_free(body);
        respond_bad_request(c, "缺少 im_user_id");
        return;
    }

    csilk_json_t* jp = (csilk_json_t*)csilk_get(c, "jwt_payload");
    const char*   jtype = jp ? csilk_json_get_string(jp, "type") : NULL;
    const char*   jti = jp ? csilk_json_get_string(jp, "jti") : NULL;
    if (jtype && strcmp(jtype, "im_bind") == 0 && jti && jti[0]) {
        char    nonce_key[64];
        int64_t exp = csilk_json_as_int64(csilk_json_get(jp, "exp"), 0);
        snprintf(nonce_key, sizeof(nonce_key), "im_bind:%s", jti);
        if (ai_confirmation_consume_custom_nonce(nonce_key, user_id, exp) != AI_CONFIRM_OK) {
            csilk_json_free(body);
            respond_error(c, 1004, "绑定码已被使用，请重新生成");
            return;
        }
    }

    csilk_json_t* data = NULL;
    int           code = 0;
    char          err_buf[256] = {0};
    int           rc = im_bot_usecase_bind(db_get_pool(),
                                           c,
                                           user_id,
                                           platform_buf,
                                           im_user_id,
                                           &data,
                                           &code,
                                           err_buf,
                                           sizeof(err_buf));
    csilk_json_free(body);
    if (rc != 0 || !data) {
        respond_error(c, code ? code : 500, err_buf[0] ? err_buf : "绑定失败");
        return;
    }
    respond_ok(c, data);
}

static void
api_im_task_get(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }

    int64_t task_id = parse_query_int_strict(csilk_ctx_get_param(c, "id"), -1);
    if (task_id <= 0) {
        respond_bad_request(c, "无效的任务 ID");
        return;
    }

    csilk_json_t* task = im_bot_usecase_get_chat_task(db_get_pool(), user_id, task_id);
    if (!task) {
        respond_not_found(c);
        return;
    }
    respond_ok(c, task);
}

static int
im_chat_token_matches_ex(csilk_ctx_t* c, const char* platform, const char* im_user_id, bool reject_bind)
{
    csilk_json_t* jp = (csilk_json_t*)csilk_get(c, "jwt_payload");
    const char*   jtype = jp ? csilk_json_get_string(jp, "type") : NULL;
    if (reject_bind && jtype && strcmp(jtype, "im_bind") == 0) {
        return 0;
    }
    if (jtype && strcmp(jtype, "im_chat") == 0) {
        const char* tok_p = csilk_json_get_string(jp, "im_p");
        const char* tok_u = csilk_json_get_string(jp, "im_u");
        if (!tok_p || strcmp(tok_p, platform) != 0 || !tok_u ||
            strcmp(tok_u, im_user_id) != 0) {
            return 0;
        }
    }
    return 1;
}

static int
im_chat_token_matches(csilk_ctx_t* c, const char* platform, const char* im_user_id)
{
    return im_chat_token_matches_ex(c, platform, im_user_id, false);
}

static void
api_im_chat(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    char platform_buf[16];
    if (!im_platform_param_safe(c, platform_buf, sizeof(platform_buf))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }
    const char* im_user_id = csilk_json_get_string(body, "im_user_id");
    const char* message = csilk_json_get_string(body, "message");
    const char* image_data_uri = csilk_json_get_string(body, "image_data_uri");
    if (!im_user_id || im_user_id[0] == 0) {
        csilk_json_free(body);
        respond_bad_request(c, "缺少 im_user_id");
        return;
    }
    if ((!message || message[0] == 0) && (!image_data_uri || image_data_uri[0] == 0)) {
        csilk_json_free(body);
        respond_bad_request(c, "message 与 image_data_uri 不能同时为空");
        return;
    }

    if (!im_chat_token_matches(c, platform_buf, im_user_id)) {
        csilk_json_free(body);
        respond_error(c, 1004, "IM 令牌与当前账号不匹配");
        return;
    }

    csilk_json_t* sync_data = NULL;
    int64_t       task_id = 0;
    bool          deduplicated = false;
    int64_t       session_id = 0;
    int           code = 0;
    char          err_buf[256] = {0};

    int rc = im_bot_usecase_chat_submit_ext(db_get_pool(),
                                            user_id,
                                            platform_buf,
                                            im_user_id,
                                            message,
                                            image_data_uri,
                                            NULL,
                                            &sync_data,
                                            &task_id,
                                            &deduplicated,
                                            &session_id,
                                            &code,
                                            err_buf,
                                            sizeof(err_buf));
    csilk_json_free(body);

    if (rc != 0) {
        respond_error(c, code ? code : 500, err_buf[0] ? err_buf : "提交异步 AI 查账任务失败");
        return;
    }
    if (sync_data) {
        respond_ok(c, sync_data);
        return;
    }

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_int(extra, "bound", 1);
    csilk_json_add_int(extra, "session_id", session_id);
    mf_async_task_respond_submitted(c, task_id, "im_chat", deduplicated, extra);
}

static void
api_im_bind_auth(csilk_ctx_t* c)
{
    char platform_buf[16];
    if (!im_platform_param_safe(c, platform_buf, sizeof(platform_buf))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }
    const char* im_user_id = csilk_json_get_string(body, "im_user_id");
    const char* username = csilk_json_get_string(body, "username");
    const char* password = csilk_json_get_string(body, "password");
    if (!im_user_id || im_user_id[0] == 0 || !username || username[0] == 0 || !password ||
        password[0] == 0) {
        csilk_json_free(body);
        respond_bad_request(c, "缺少 im_user_id / username / password");
        return;
    }

    csilk_json_t* data = NULL;
    int           code = 0;
    char          err_buf[256] = {0};
    int           rc = im_bot_usecase_bind_auth(db_get_pool(),
                                                c,
                                                platform_buf,
                                                im_user_id,
                                                username,
                                                password,
                                                &data,
                                                &code,
                                                err_buf,
                                                sizeof(err_buf));
    csilk_json_free(body);

    if (rc != 0 || !data) {
        respond_error(c, code ? code : 500, err_buf[0] ? err_buf : "绑定失败");
        return;
    }
    respond_ok(c, data);
}

static void
api_im_bindings_capability(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   platform = body ? csilk_json_get_string(body, "platform") : NULL;
    const char*   im_user_id = body ? csilk_json_get_string(body, "im_user_id") : NULL;
    const char*   scope = body ? csilk_json_get_string(body, "scope") : NULL;
    if (!im_platform_valid(platform) || !im_user_id || !im_user_id[0] || !im_bot_scope_is_valid(scope)) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "缺少合法的 platform、im_user_id 或 scope");
        return;
    }
    char plat_buf[16] = {0}, uid_buf[256] = {0}, scope_buf[32] = {0};
    snprintf(plat_buf, sizeof(plat_buf), "%s", platform);
    snprintf(uid_buf, sizeof(uid_buf), "%s", im_user_id);
    snprintf(scope_buf, sizeof(scope_buf), "%s", scope);
    csilk_json_free(body);

    int  code = 0;
    char err[256] = {0};
    int  rc = im_bot_usecase_set_binding_scope(
        db_get_pool(), user_id, plat_buf, uid_buf, scope_buf, &code, err, sizeof(err));
    if (rc != 0) {
        respond_error(c, code ? code : 500, err[0] ? err : "更新能力档失败");
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "platform", plat_buf);
    csilk_json_add_string(data, "im_user_id", uid_buf);
    csilk_json_add_string(data, "scope", scope_buf);
    respond_ok(c, data);
}

static void
api_im_pending_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    const char* q_plat = csilk_ctx_get_query(c, "platform");
    const char* q_status = csilk_ctx_get_query(c, "status");
    char        plat_buf[16] = {0}, status_buf[32] = {0};
    if (q_plat && q_plat[0]) {
        if (!im_platform_valid(q_plat)) {
            respond_bad_request(c, "未知的 IM 平台");
            return;
        }
        snprintf(plat_buf, sizeof(plat_buf), "%s", q_plat);
    }
    if (q_status && q_status[0]) {
        snprintf(status_buf, sizeof(status_buf), "%s", q_status);
    }
    csilk_json_t* list = im_bot_usecase_list_pending_actions(
        db_get_pool(), user_id, plat_buf[0] ? plat_buf : NULL, NULL, status_buf[0] ? status_buf : NULL);
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_object(data, "list", list ? list : csilk_json_array());
    respond_ok(c, data);
}

static void
api_im_pending_confirm(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    const char* raw_code = csilk_ctx_get_param(c, "code");
    char        code_buf[32] = {0};
    if (raw_code) {
        snprintf(code_buf, sizeof(code_buf), "%s", raw_code);
    }
    csilk_json_t* body = mf_bind_json(c);
    csilk_json_t* overrides = body ? csilk_json_get(body, "overrides") : NULL;

    char*   reply = NULL;
    int64_t record_id = 0;
    int     code = 0;
    char    err[256] = {0};
    int     rc = im_bot_usecase_confirm_action(db_get_pool(),
                                           user_id,
                                           NULL,
                                           NULL,
                                           0,
                                           code_buf,
                                           overrides,
                                           false,
                                           &reply,
                                           &record_id,
                                           &code,
                                           err,
                                           sizeof(err));
    if (body) {
        csilk_json_free(body);
    }
    if (rc != 0) {
        respond_error(c, code ? code : 1004, err[0] ? err : "确认失败");
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "reply", reply ? reply : "");
    csilk_json_add_int(data, "record_id", record_id);
    free(reply);
    respond_ok(c, data);
}

static void
api_im_pending_cancel(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    const char* raw_code = csilk_ctx_get_param(c, "code");
    char        code_buf[32] = {0};
    if (raw_code) {
        snprintf(code_buf, sizeof(code_buf), "%s", raw_code);
    }
    int  code = 0;
    char err[256] = {0};
    int  rc =
        im_bot_usecase_cancel_action(db_get_pool(), user_id, NULL, NULL, code_buf, &code, err, sizeof(err));
    if (rc != 0) {
        respond_error(c, code ? code : 1004, err[0] ? err : "取消失败");
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "code", code_buf);
    csilk_json_add_string(data, "status", "cancelled");
    respond_ok(c, data);
}

static void
api_im_platform_confirm(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    char plat[16] = {0};
    if (!im_platform_param_safe(c, plat, sizeof(plat))) {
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
    if (!im_chat_token_matches_ex(c, plat, im_uid, true)) {
        csilk_json_free(body);
        respond_error(c, 1004, "IM 令牌与当前账号不匹配");
        return;
    }
    char* reply = NULL;
    int   code = 0;
    char  err[256] = {0};
    int   rc = im_bot_usecase_confirm_action(db_get_pool(),
                                           user_id,
                                           plat,
                                           im_uid,
                                           0,
                                           confirm_code,
                                           NULL,
                                           true,
                                           &reply,
                                           NULL,
                                           &code,
                                           err,
                                           sizeof(err));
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
api_im_platform_cancel(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    char plat[16] = {0};
    if (!im_platform_param_safe(c, plat, sizeof(plat))) {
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
    if (!im_chat_token_matches_ex(c, plat, im_uid, true)) {
        csilk_json_free(body);
        respond_error(c, 1004, "IM 令牌与当前账号不匹配");
        return;
    }
    char code_copy[32] = {0};
    snprintf(code_copy, sizeof(code_copy), "%s", confirm_code);
    int  code = 0;
    char err[256] = {0};
    int  rc =
        im_bot_usecase_cancel_action(db_get_pool(), user_id, plat, im_uid, code_copy, &code, err, sizeof(err));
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
api_im_platform_pending(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    char plat[16] = {0};
    if (!im_platform_param_safe(c, plat, sizeof(plat))) {
        respond_bad_request(c, "未知的 IM 平台");
        return;
    }
    const char* raw_uid = csilk_ctx_get_query(c, "im_user_id");
    if (!raw_uid || !raw_uid[0]) {
        respond_bad_request(c, "缺少 im_user_id");
        return;
    }
    if (!im_chat_token_matches_ex(c, plat, raw_uid, true)) {
        respond_error(c, 1004, "IM 令牌与当前账号不匹配");
        return;
    }
    csilk_json_t* list =
        im_bot_usecase_list_pending_actions(db_get_pool(), user_id, plat, raw_uid, "pending");
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_object(data, "list", list ? list : csilk_json_array());
    respond_ok(c, data);
}

void
register_im_bot_routes(csilk_app_t* app)
{
    if (!app) {
        return;
    }
    csilk_app_post(app, "/api/im/bindings/token", api_im_bindings_token);
    csilk_app_get(app, "/api/im/bindings", api_im_bindings_list);
    csilk_app_delete(app, "/api/im/bindings", api_im_bindings_unbind);
    csilk_app_put(app, "/api/im/bindings/capability", api_im_bindings_capability);
    csilk_app_get(app, "/api/im/pending-actions", api_im_pending_list);
    csilk_app_post(app, "/api/im/pending-actions/:code/confirm", api_im_pending_confirm);
    csilk_app_post(app, "/api/im/pending-actions/:code/cancel", api_im_pending_cancel);
    csilk_app_post(app, "/api/im/:platform/bind", api_im_bind);
    csilk_app_post(app, "/api/im/:platform/bind-auth", api_im_bind_auth);
    csilk_app_post(app, "/api/im/:platform/chat", api_im_chat);
    csilk_app_post(app, "/api/im/:platform/confirm", api_im_platform_confirm);
    csilk_app_post(app, "/api/im/:platform/cancel", api_im_platform_cancel);
    csilk_app_get(app, "/api/im/:platform/pending", api_im_platform_pending);
    csilk_app_get(app, "/api/im/tasks/:id", api_im_task_get);
    register_im_bot_gateway_routes(app);
}
