#include "application/ai/im_bot_pending_helpers.h"

#include "application/ai/im_bot_confirm_usecases.h"
#include "common/db.h"
#include "core/financial/decimal.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"

#include <ctype.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
helper_set_err(char* err, size_t cap, const char* msg)
{
    if (err && cap > 0) {
        snprintf(err, cap, "%s", msg ? msg : "");
    }
}

static bool
is_override_key_allowed(const char* action_type, const char* key)
{
    static const char* const kExp[] = {"type", "amount", "date", "category_id", "asset_id", "note", NULL};
    static const char* const kTrf[] = {
        "amount", "from_asset_id", "to_asset_id", "date", "note", "currency", NULL};
    static const char* const kTx[] = {"transaction_type",
                                      "asset_id",
                                      "linked_asset_id",
                                      "amount",
                                      "quantity",
                                      "price",
                                      "fee",
                                      "date",
                                      "note",
                                      NULL};
    const char* const*       list = NULL;
    if (strcmp(action_type, "daily_expense") == 0) {
        list = kExp;
    } else if (strcmp(action_type, "transfer") == 0) {
        list = kTrf;
    } else if (strcmp(action_type, "transaction") == 0) {
        list = kTx;
    }
    if (!list || !key) {
        return false;
    }
    for (size_t i = 0; list[i]; i++) {
        if (strcmp(list[i], key) == 0) {
            return true;
        }
    }
    return false;
}

static bool
is_numeric_override_key(const char* key)
{
    static const char* const kNumKeys[] = {"amount",
                                           "category_id",
                                           "asset_id",
                                           "from_asset_id",
                                           "to_asset_id",
                                           "linked_asset_id",
                                           "quantity",
                                           "price",
                                           "fee",
                                           NULL};
    if (!key) {
        return false;
    }
    for (size_t i = 0; kNumKeys[i]; i++) {
        if (strcmp(kNumKeys[i], key) == 0) {
            return true;
        }
    }
    return false;
}

static bool
is_int_id_key(const char* key)
{
    return key && (strcmp(key, "category_id") == 0 || strcmp(key, "asset_id") == 0 ||
                   strcmp(key, "from_asset_id") == 0 || strcmp(key, "to_asset_id") == 0 ||
                   strcmp(key, "linked_asset_id") == 0);
}

static int
parse_nonneg_int64_str(const char* s, int64_t* out)
{
    if (!s || !s[0]) {
        return -1;
    }
    char*     end = NULL;
    long long v = strtoll(s, &end, 10);
    if (!end || *end != '\0' || v < 0) {
        return -1;
    }
    *out = (int64_t)v;
    return 0;
}

int
im_pending_validate_overrides(const char*         action_type,
                              const csilk_json_t* overrides,
                              csilk_json_t**      out_norm,
                              char*               err,
                              size_t              err_cap)
{
    if (!overrides || !csilk_json_is_object(overrides)) {
        helper_set_err(err, err_cap, "overrides 必须为 JSON 对象");
        return -1;
    }
    csilk_json_t* norm = csilk_json_object();
    if (!norm) {
        return -1;
    }
    size_t n = csilk_json_object_size(overrides);
    for (size_t i = 0; i < n; i++) {
        const char*         k = csilk_json_object_key(overrides, i);
        const csilk_json_t* v = csilk_json_object_val(overrides, i);
        if (!k || !v || !is_override_key_allowed(action_type, k)) {
            csilk_json_free(norm);
            helper_set_err(err, err_cap, "包含不支持编辑的草案字段");
            return -1;
        }
        if (is_numeric_override_key(k)) {
            if (csilk_json_is_string(v)) {
                const char* s = csilk_json_string_value(v);
                if (is_int_id_key(k)) {
                    int64_t iv = 0;
                    if (parse_nonneg_int64_str(s, &iv) != 0) {
                        csilk_json_free(norm);
                        helper_set_err(err, err_cap, "关联 ID 非法");
                        return -1;
                    }
                    csilk_json_add_number(norm, k, (double)iv);
                } else {
                    decimal_t d = decimal_zero();
                    if (!s || !s[0] || decimal_from_string(s, &d) != DECIMAL_OK) {
                        csilk_json_free(norm);
                        helper_set_err(err, err_cap, "数值字段格式无效");
                        return -1;
                    }
                    csilk_json_add_string(norm, k, s);
                }
            } else if (csilk_json_is_number(v)) {
                double num = csilk_json_number_value(v);
                if (is_int_id_key(k)) {
                    if (num < 0) {
                        csilk_json_free(norm);
                        helper_set_err(err, err_cap, "关联 ID 非法");
                        return -1;
                    }
                    csilk_json_add_number(norm, k, num);
                } else {
                    decimal_t d = decimal_zero();
                    char      dbuf[64] = {0};
                    if (decimal_from_double(num, 8, &d) != DECIMAL_OK ||
                        decimal_to_string(d, dbuf, sizeof(dbuf)) != DECIMAL_OK) {
                        csilk_json_free(norm);
                        helper_set_err(err, err_cap, "数值字段越界");
                        return -1;
                    }
                    csilk_json_add_string(norm, k, dbuf);
                }
            } else {
                csilk_json_free(norm);
                helper_set_err(err, err_cap, "数值字段类型错误");
                return -1;
            }
        } else {
            if (!csilk_json_is_string(v)) {
                csilk_json_free(norm);
                helper_set_err(err, err_cap, "文本字段必须为字符串");
                return -1;
            }
            const char* s = csilk_json_string_value(v);
            if (strcmp(k, "type") == 0 && strcmp(s, "expense") != 0 && strcmp(s, "income") != 0) {
                csilk_json_free(norm);
                helper_set_err(err, err_cap, "收支类型必须为 expense 或 income");
                return -1;
            }
            csilk_json_add_string(norm, k, s ? s : "");
        }
    }
    *out_norm = norm;
    return 0;
}

csilk_json_t*
im_pending_merge_args_with_overrides(const csilk_json_t* orig_args,
                                     const csilk_json_t* norm_overrides)
{
    csilk_json_t* dst = csilk_json_object();
    if (!dst || !orig_args) {
        if (dst) {
            csilk_json_free(dst);
        }
        return NULL;
    }
    size_t n = csilk_json_object_size(orig_args);
    for (size_t i = 0; i < n; i++) {
        const char*         k = csilk_json_object_key(orig_args, i);
        const csilk_json_t* v = csilk_json_object_val(orig_args, i);
        if (!k || !v) {
            continue;
        }
        if (norm_overrides && csilk_json_get(norm_overrides, k) != NULL) {
            continue;
        }
        csilk_json_add_object(dst, k, csilk_json_copy((csilk_json_t*)v));
    }
    if (norm_overrides) {
        size_t on = csilk_json_object_size(norm_overrides);
        for (size_t i = 0; i < on; i++) {
            const char*         k = csilk_json_object_key(norm_overrides, i);
            const csilk_json_t* v = csilk_json_object_val(norm_overrides, i);
            if (k && v) {
                csilk_json_add_object(dst, k, csilk_json_copy((csilk_json_t*)v));
            }
        }
    }
    return dst;
}

csilk_json_t*
im_bot_usecase_list_pending_actions(void*       pool,
                                    int64_t     user_id,
                                    const char* platform_opt,
                                    const char* im_user_id_opt,
                                    const char* status_opt)
{
    csilk_json_t* out = csilk_json_array();
    if (!pool || user_id <= 0 || !out) {
        return out ? out : csilk_json_array();
    }
    int64_t       now = (int64_t)time(NULL);
    csilk_json_t* rows = mf_im_bot_pending_action_list(
        (csilk_db_pool_t*)pool, user_id, platform_opt, im_user_id_opt, status_opt, now, 50);
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return out;
    }
    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* row = csilk_json_array_get(rows, i);
        if (!row) {
            continue;
        }
        csilk_json_t* item = csilk_json_object();
        const char*   code = csilk_json_get_string(row, "code");
        const char*   at = csilk_json_get_string(row, "action_type");
        const char*   src = csilk_json_get_string(row, "source");
        const char*   st = csilk_json_get_string(row, "status");
        const char*   plat = csilk_json_get_string(row, "platform");
        const char*   imu = csilk_json_get_string(row, "im_user_id");
        const char*   args_s = csilk_json_get_string(row, "args_json");
        const char*   sum_s = csilk_json_get_string(row, "summary_json");
        int64_t       exp_at = db_get_int(row, "expires_at");
        if (strcmp(st ? st : "pending", "pending") == 0 && exp_at <= now) {
            st = "expired";
        }
        csilk_json_add_string(item, "code", code ? code : "");
        csilk_json_add_string(item, "action_type", at ? at : "daily_expense");
        csilk_json_add_string(item, "source", src ? src : "chat");
        csilk_json_add_string(item, "status", st ? st : "pending");
        csilk_json_add_string(item, "platform", plat ? plat : "wechat");
        csilk_json_add_string(item, "im_user_id", imu ? imu : "");
        csilk_json_add_int(item, "ledger_id", db_get_int(row, "ledger_id"));
        csilk_json_add_int(item, "session_id", db_get_int(row, "session_id"));
        csilk_json_add_int(item, "expires_at", exp_at);
        csilk_json_add_int(item, "created_at", db_get_int(row, "created_at"));

        csilk_json_t* args_obj = (args_s && args_s[0]) ? csilk_json_parse(args_s) : NULL;
        csilk_json_add_object(item, "args", args_obj ? args_obj : csilk_json_object());
        csilk_json_t* sum_obj = (sum_s && sum_s[0]) ? csilk_json_parse(sum_s) : NULL;
        csilk_json_add_object(item, "summary", sum_obj ? sum_obj : csilk_json_object());
        csilk_json_array_append(out, item);
    }
    csilk_json_free(rows);
    return out;
}

static void
copy_str_if_present(csilk_json_t* dst, const csilk_json_t* src, const char* key)
{
    const char* v = src ? csilk_json_get_string(src, key) : NULL;
    if (v && v[0]) {
        csilk_json_add_string(dst, key, v);
    }
}

static void
copy_dec_if_present(csilk_json_t* dst, const csilk_json_t* src, const char* key)
{
    char        buf[64] = {0};
    const char* s = src ? db_get_decimal_str(src, key, buf, sizeof(buf)) : NULL;
    if (s && s[0]) {
        csilk_json_add_string(dst, key, s);
    }
}

char*
im_bot_build_action_summary_json(const char* action_type, const csilk_json_t* tool_res)
{
    csilk_json_t* sum = csilk_json_object();
    if (!sum) {
        return strdup("{}");
    }
    csilk_json_add_string(sum, "action_type", action_type ? action_type : "daily_expense");
    copy_dec_if_present(sum, tool_res, "amount");
    copy_str_if_present(sum, tool_res, "currency");
    copy_str_if_present(sum, tool_res, "date");
    copy_str_if_present(sum, tool_res, "note");
    copy_str_if_present(sum, tool_res, "type");
    copy_str_if_present(sum, tool_res, "category_name");
    copy_str_if_present(sum, tool_res, "asset_name");
    copy_str_if_present(sum, tool_res, "from_asset_name");
    copy_str_if_present(sum, tool_res, "to_asset_name");
    copy_str_if_present(sum, tool_res, "transaction_type");
    copy_str_if_present(sum, tool_res, "linked_asset_name");
    copy_dec_if_present(sum, tool_res, "quantity");
    copy_dec_if_present(sum, tool_res, "price");
    copy_dec_if_present(sum, tool_res, "fee");
    char* s = csilk_json_serialize(sum, NULL);
    csilk_json_free(sum);
    return s ? s : strdup("{}");
}

char*
im_bot_strip_draft_tokens(const char* text)
{
    if (!text) {
        return NULL;
    }
    size_t len = strlen(text);
    char*  out = (char*)malloc(len + 1);
    if (!out) {
        return NULL;
    }
    size_t j = 0;
    for (size_t i = 0; i < len;) {
        if (strncmp(text + i, "mf_v2.", 6) == 0) {
            i += 6;
            while (i < len && !isspace((unsigned char)text[i])) {
                i++;
            }
            continue;
        }
        out[j++] = text[i++];
    }
    out[j] = '\0';
    return out;
}

int
im_bot_generate_confirm_code(char* out, size_t cap)
{
    static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    const size_t      alen = sizeof(alphabet) - 1;
    unsigned char     rnd[8];
    if (!out || cap < 9 || RAND_bytes(rnd, (int)sizeof(rnd)) != 1) {
        return -1;
    }
    for (size_t i = 0; i < 8; i++) {
        out[i] = alphabet[rnd[i] % alen];
    }
    out[8] = '\0';
    OPENSSL_cleanse(rnd, sizeof(rnd));
    return 0;
}
