#include "application/ai/im_bot_gateway_usecases.h"

#include "application/ai/im_bot_confirm_usecases.h"
#include "application/ai/im_bot_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "domain/auth/entity.h"
#include "infrastructure/repositories/auth_repo_impl.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "services/ai/policy/confirmation.h"

#include <stdio.h>
#include <string.h>

static void
gw_set_err(char* err, size_t cap, const char* msg)
{
    if (err && cap > 0) {
        snprintf(err, cap, "%s", msg ? msg : "");
    }
}

int
im_bot_gateway_bind(void*          pool,
                    csilk_ctx_t*   c,
                    const char*    platform,
                    const char*    im_user_id,
                    const char*    bind_token,
                    csilk_json_t** out_data,
                    int*           out_code,
                    char*          err,
                    size_t         err_cap)
{
    if (out_data) {
        *out_data = NULL;
    }
    if (out_code) {
        *out_code = 0;
    }
    gw_set_err(err, err_cap, "");

    if (!pool || !im_bot_platform_is_valid(platform) || !im_user_id || !im_user_id[0] ||
        !bind_token || !bind_token[0]) {
        if (out_code) {
            *out_code = 1002;
        }
        gw_set_err(err, err_cap, "缺少合法的 platform、im_user_id 或 bind_token");
        return -1;
    }

    const char* secret = config_secret_get("JWT_SECRET", NULL, 0);
    if (!secret || !secret[0]) {
        if (out_code) {
            *out_code = 500;
        }
        gw_set_err(err, err_cap, "JWT_SECRET 未配置");
        return -1;
    }

    csilk_jwt_options_t opts = {
        .algorithm = CSILK_JWT_HS256,
        .flags = CSILK_JWT_REQUIRE_EXP,
        .leeway_sec = 0,
    };
    csilk_json_t* payload =
        csilk_jwt_verify_options(c, bind_token, secret, strlen(secret), &opts);
    if (!payload) {
        if (out_code) {
            *out_code = 1001;
        }
        gw_set_err(err, err_cap, "绑定码无效或已过期");
        return -1;
    }

    const char* jtype = csilk_json_get_string(payload, "type");
    const char* jti = csilk_json_get_string(payload, "jti");
    int64_t     uid = (int64_t)csilk_json_get_number(payload, "sub");
    int64_t     ver = (int64_t)csilk_json_get_number(payload, "v");
    int64_t     exp = (int64_t)csilk_json_get_number(payload, "exp");
    if (!jtype || strcmp(jtype, "im_bind") != 0 || uid <= 0 || !jti || !jti[0]) {
        csilk_json_free(payload);
        if (out_code) {
            *out_code = 1001;
        }
        gw_set_err(err, err_cap, "绑定码类型不合法");
        return -1;
    }

    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    mf_user_t        user = {0};
    if (mf_auth_repo_get_by_id(db_pool, uid, &user) != 0 || user.id <= 0 || user.disabled ||
        user.token_version != ver) {
        csilk_json_free(payload);
        if (out_code) {
            *out_code = 1001;
        }
        gw_set_err(err, err_cap, "绑定用户状态已失效");
        return -1;
    }

    char nonce_key[64];
    snprintf(nonce_key, sizeof(nonce_key), "im_bind:%s", jti);
    csilk_json_free(payload);
    if (ai_confirmation_consume_custom_nonce(nonce_key, uid, exp) != AI_CONFIRM_OK) {
        if (out_code) {
            *out_code = 1004;
        }
        gw_set_err(err, err_cap, "绑定码已被使用，请重新生成");
        return -1;
    }

    return im_bot_usecase_bind(
        pool, c, uid, platform, im_user_id, out_data, out_code, err, err_cap);
}

int
im_bot_gateway_chat_ext(void*          pool,
                        const char*    platform,
                        const char*    im_user_id,
                        const char*    message,
                        const char*    image_data_uri,
                        csilk_json_t** out_sync,
                        int64_t*       out_task_id,
                        bool*          out_dedup,
                        int64_t*       out_session_id,
                        int*           out_code,
                        char*          err,
                        size_t         err_cap)
{
    if (out_sync) {
        *out_sync = NULL;
    }
    if (out_code) {
        *out_code = 0;
    }
    gw_set_err(err, err_cap, "");

    bool has_msg = (message && message[0] != '\0');
    bool has_img = (image_data_uri && image_data_uri[0] != '\0');
    if (!pool || !im_bot_platform_is_valid(platform) || !im_user_id || !im_user_id[0] ||
        (!has_msg && !has_img)) {
        if (out_code) {
            *out_code = 1002;
        }
        gw_set_err(err, err_cap, "缺少 platform、im_user_id 或消息/图片内容");
        return -1;
    }

    char    scope[32] = "readonly";
    int64_t mf_uid =
        mf_im_bot_repo_lookup((csilk_db_pool_t*)pool, platform, im_user_id, scope, sizeof(scope));
    if (mf_uid <= 0) {
        csilk_json_t* data = csilk_json_object();
        csilk_json_add_string(data,
                              "reply",
                              "尚未绑定。请先到 App「IM 机器人」生成绑定码，发送 /bind <绑定码> "
                              "完成绑定。");
        csilk_json_add_int(data, "bound", 0);
        *out_sync = data;
        return 0;
    }
    return im_bot_usecase_chat_submit_ext(pool,
                                          mf_uid,
                                          platform,
                                          im_user_id,
                                          message,
                                          image_data_uri,
                                          scope,
                                          out_sync,
                                          out_task_id,
                                          out_dedup,
                                          out_session_id,
                                          out_code,
                                          err,
                                          err_cap);
}

int
im_bot_gateway_chat(void*          pool,
                    const char*    platform,
                    const char*    im_user_id,
                    const char*    message,
                    csilk_json_t** out_sync,
                    int64_t*       out_task_id,
                    bool*          out_dedup,
                    int64_t*       out_session_id,
                    int*           out_code,
                    char*          err,
                    size_t         err_cap)
{
    return im_bot_gateway_chat_ext(pool,
                                   platform,
                                   im_user_id,
                                   message,
                                   NULL,
                                   out_sync,
                                   out_task_id,
                                   out_dedup,
                                   out_session_id,
                                   out_code,
                                   err,
                                   err_cap);
}

int
im_bot_gateway_confirm(void*       pool,
                       const char* platform,
                       const char* im_user_id,
                       const char* confirm_code,
                       char**      out_reply,
                       int*        out_code,
                       char*       err,
                       size_t      err_cap)
{
    if (!pool || !im_bot_platform_is_valid(platform) || !im_user_id || !im_user_id[0]) {
        if (out_code) {
            *out_code = 1002;
        }
        gw_set_err(err, err_cap, "缺少合法的 platform 或 im_user_id");
        return -1;
    }
    char    scope[32] = "readonly";
    int64_t mf_uid =
        mf_im_bot_repo_lookup((csilk_db_pool_t*)pool, platform, im_user_id, scope, sizeof(scope));
    if (mf_uid <= 0) {
        if (out_code) {
            *out_code = 1004;
        }
        gw_set_err(err, err_cap, "该 IM 账号尚未绑定");
        return -1;
    }
    return im_bot_usecase_confirm_action(pool,
                                         mf_uid,
                                         platform,
                                         im_user_id,
                                         0,
                                         confirm_code,
                                         NULL,
                                         true,
                                         out_reply,
                                         NULL,
                                         out_code,
                                         err,
                                         err_cap);
}

int
im_bot_gateway_cancel(void*       pool,
                      const char* platform,
                      const char* im_user_id,
                      const char* confirm_code,
                      int*        out_code,
                      char*       err,
                      size_t      err_cap)
{
    if (!pool || !im_bot_platform_is_valid(platform) || !im_user_id || !im_user_id[0]) {
        if (out_code) {
            *out_code = 1002;
        }
        gw_set_err(err, err_cap, "缺少合法的 platform 或 im_user_id");
        return -1;
    }
    char    scope[32] = "readonly";
    int64_t mf_uid =
        mf_im_bot_repo_lookup((csilk_db_pool_t*)pool, platform, im_user_id, scope, sizeof(scope));
    if (mf_uid <= 0) {
        if (out_code) {
            *out_code = 1004;
        }
        gw_set_err(err, err_cap, "该 IM 账号尚未绑定");
        return -1;
    }
    return im_bot_usecase_cancel_action(
        pool, mf_uid, platform, im_user_id, confirm_code, out_code, err, err_cap);
}

int
im_bot_gateway_pending(void*          pool,
                       const char*    platform,
                       const char*    im_user_id,
                       csilk_json_t** out_list,
                       int*           out_code,
                       char*          err,
                       size_t         err_cap)
{
    if (out_list) {
        *out_list = NULL;
    }
    if (out_code) {
        *out_code = 0;
    }
    gw_set_err(err, err_cap, "");
    if (!pool || !im_bot_platform_is_valid(platform) || !im_user_id || !im_user_id[0]) {
        if (out_code) {
            *out_code = 1002;
        }
        gw_set_err(err, err_cap, "缺少合法的 platform 或 im_user_id");
        return -1;
    }
    char    scope[32] = "readonly";
    int64_t mf_uid =
        mf_im_bot_repo_lookup((csilk_db_pool_t*)pool, platform, im_user_id, scope, sizeof(scope));
    if (mf_uid <= 0) {
        if (out_code) {
            *out_code = 1004;
        }
        gw_set_err(err, err_cap, "该 IM 账号尚未绑定");
        return -1;
    }
    if (out_list) {
        *out_list =
            im_bot_usecase_list_pending_actions(pool, mf_uid, platform, im_user_id, "pending");
    }
    return 0;
}

csilk_json_t*
im_bot_gateway_task(
    void* pool, const char* platform, const char* im_user_id, int64_t task_id, int* out_code)
{
    if (out_code) {
        *out_code = 0;
    }
    if (!pool || !im_bot_platform_is_valid(platform) || !im_user_id || !im_user_id[0] ||
        task_id <= 0) {
        if (out_code) {
            *out_code = 1002;
        }
        return NULL;
    }
    int64_t mf_uid =
        mf_im_bot_repo_lookup((csilk_db_pool_t*)pool, platform, im_user_id, NULL, 0);
    if (mf_uid <= 0) {
        if (out_code) {
            *out_code = 1004;
        }
        return NULL;
    }
    csilk_json_t* task = im_bot_usecase_get_chat_task(pool, mf_uid, task_id);
    if (!task && out_code) {
        *out_code = 1003;
    }
    return task;
}
