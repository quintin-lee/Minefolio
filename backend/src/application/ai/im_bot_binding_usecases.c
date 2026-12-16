/**
 * @file im_bot_binding_usecases.c
 * @brief IM 机器人绑定关系与绑定码签发/自助绑码用例实现
 */

#include "application/ai/im_bot_usecases.h"
#include "application/auth/usecases.h"
#include "common/db.h"
#include "common/jwt.h"
#include "common/mf_bcrypt.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"

#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char*
im_bot_usecase_generate_bind_token(void* pool, csilk_ctx_t* c, int64_t user_id)
{
    int       token_version = 0;
    mf_user_t user = {0};
    if (pool && mf_auth_repo_get_by_id((csilk_db_pool_t*)pool, user_id, &user) == 0) {
        token_version = (int)user.token_version;
    }
    return jwt_generate_im_bind_token(c, user_id, token_version, 300);
}

csilk_json_t*
im_bot_usecase_list_bindings_paged(
    void* pool, int64_t user_id, int64_t page, int64_t page_size, int64_t* out_total)
{
    if (!pool || user_id < 0) {
        if (out_total) {
            *out_total = 0;
        }
        return csilk_json_array();
    }
    csilk_json_t* list = mf_im_bot_repo_list_for_user_paged(
        (csilk_db_pool_t*)pool, user_id, page, page_size, out_total);
    return list ? list : csilk_json_array();
}

csilk_json_t*
im_bot_usecase_list_bindings(void* pool, int64_t user_id)
{
    return im_bot_usecase_list_bindings_paged(pool, user_id, 1, 500, NULL);
}

int
im_bot_usecase_unbind(void* pool, const char* platform, const char* im_user_id, int64_t user_id)
{
    if (!pool || !platform || !im_user_id || user_id < 0) {
        return -1;
    }
    return mf_im_bot_repo_unbind((csilk_db_pool_t*)pool, platform, im_user_id, user_id);
}

int
im_bot_usecase_bind(void*          pool,
                    csilk_ctx_t*   c,
                    int64_t        user_id,
                    const char*    platform,
                    const char*    im_user_id,
                    csilk_json_t** out_data,
                    int*           out_code,
                    char*          err_buf,
                    size_t         err_cap)
{
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    char             pre_scope[32] = "readonly";
    int64_t          pre_bound =
        mf_im_bot_repo_lookup(db_pool, platform, im_user_id, pre_scope, sizeof(pre_scope));
    if (pre_bound > 0 && pre_bound != user_id) {
        *out_code = 1004;
        snprintf(err_buf, err_cap, "该 IM 账号已被其他用户绑定");
        return -1;
    }

    int rc = mf_im_bot_repo_upsert(db_pool, platform, im_user_id, user_id, "readonly");
    if (rc != 0) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "绑定失败");
        return -1;
    }

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "platform", platform);
    csilk_json_add_string(data, "im_user_id", im_user_id);
    csilk_json_add_string(data, "scope", "readonly");
    csilk_json_add_string(data, "message", "绑定成功，现在可以问我持仓/汇率了");

    int       token_version = 0;
    mf_user_t user = {0};
    if (mf_auth_repo_get_by_id(db_pool, user_id, &user) == 0) {
        token_version = (int)user.token_version;
    }
    char* long_token =
        jwt_generate_im_chat_token(c, user_id, token_version, platform, im_user_id, 365 * 86400);
    if (long_token) {
        csilk_json_add_string(data, "bind_token", long_token);
        free(long_token);
    }

    *out_data = data;
    *out_code = 0;
    return 0;
}

int
im_bot_usecase_bind_auth(void*          pool,
                         csilk_ctx_t*   c,
                         const char*    platform,
                         const char*    im_user_id,
                         const char*    username,
                         const char*    password,
                         csilk_json_t** out_data,
                         int*           out_code,
                         char*          err_buf,
                         size_t         err_cap)
{
    csilk_db_pool_t* db_pool = (csilk_db_pool_t*)pool;
    char             password_buf[128];
    snprintf(password_buf, sizeof(password_buf), "%s", password);

    mf_user_t user;
    memset(&user, 0, sizeof(user));
    int rc = mf_auth_repo_find_by_username(db_pool, username, &user);

    if (rc != 0 || user.id <= 0 || user.password_hash[0] == 0) {
        mf_bcrypt_verify(password_buf,
                         strlen(password_buf),
                         "$2b$12$abcdefghijklmnopqrstuuABCDEFGHIJKLMNOPQRSTUVWXYZ01234");
        OPENSSL_cleanse(password_buf, sizeof(password_buf));
        *out_code = 1004;
        snprintf(err_buf, err_cap, "用户名或密码错误");
        return -1;
    }
    if (auth_usecase_verify_and_upgrade_password(
            pool, user.id, password_buf, strlen(password_buf), user.password_hash) != 0) {
        OPENSSL_cleanse(password_buf, sizeof(password_buf));
        *out_code = 1004;
        snprintf(err_buf, err_cap, "用户名或密码错误");
        return -1;
    }
    OPENSSL_cleanse(password_buf, sizeof(password_buf));

    if (user.disabled != 0) {
        *out_code = 1004;
        snprintf(err_buf, err_cap, "账号已被禁用，请联系管理员");
        return -1;
    }

    int is_2fa_active = (user.totp_secret[0] != '\0') &&
                        (user.totp_enabled || (user.totp_backup_codes[0] != '\0' &&
                                               strcmp(user.totp_backup_codes, "[]") != 0));
    if (is_2fa_active) {
        *out_code = 1004;
        snprintf(err_buf,
                 err_cap,
                 "该账号已启用 2FA 双因素认证，请在 Web 端生成绑定码后使用 /bind <绑定码> 绑定");
        return -1;
    }

    char    pre_scope[32] = "readonly";
    int64_t pre_bound =
        mf_im_bot_repo_lookup(db_pool, platform, im_user_id, pre_scope, sizeof(pre_scope));
    if (pre_bound > 0 && pre_bound != user.id) {
        *out_code = 1004;
        snprintf(err_buf, err_cap, "该 IM 账号已被其他用户绑定");
        return -1;
    }

    int up = mf_im_bot_repo_upsert(db_pool, platform, im_user_id, user.id, "readonly");
    if (up != 0) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "绑定失败");
        return -1;
    }

    char* bind_token = jwt_generate_im_chat_token(
        c, user.id, (int)user.token_version, platform, im_user_id, 365 * 86400);
    if (!bind_token) {
        *out_code = 500;
        snprintf(err_buf, err_cap, "生成绑定码失败");
        return -1;
    }

    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "platform", platform);
    csilk_json_add_string(data, "im_user_id", im_user_id);
    csilk_json_add_string(data, "scope", "readonly");
    csilk_json_add_string(data, "bind_token", bind_token);
    csilk_json_add_int(data, "ttl_sec", 365 * 86400);
    csilk_json_add_string(data, "message", "绑定成功，现在可以问我持仓/汇率了");
    free(bind_token);

    *out_data = data;
    *out_code = 0;
    return 0;
}
