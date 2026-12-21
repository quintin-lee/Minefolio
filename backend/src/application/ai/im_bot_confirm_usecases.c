#include "application/ai/im_bot_confirm_usecases.h"

#include "application/ai/im_bot_pending_helpers.h"
#include "application/ai/usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "services/ai/policy/confirmation.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/dispatcher.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
set_err(char* err, size_t cap, const char* msg)
{
    if (err && cap > 0) {
        snprintf(err, cap, "%s", msg ? msg : "");
    }
}

bool
im_bot_platform_is_valid(const char* platform)
{
    static const char* const kPlatforms[] = {"qq", "wechat", NULL};
    if (!platform || !platform[0]) {
        return false;
    }
    for (size_t i = 0; kPlatforms[i]; i++) {
        if (strcmp(platform, kPlatforms[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool
im_bot_scope_is_valid(const char* scope)
{
    return scope && (strcmp(scope, "readonly") == 0 || strcmp(scope, "query+confirm") == 0);
}

static int
normalize_confirm_code(const char* raw, char* out, size_t cap)
{
    if (!raw || !out || cap < 9) {
        return -1;
    }
    while (*raw && isspace((unsigned char)*raw)) {
        raw++;
    }
    size_t n = strlen(raw);
    while (n > 0 && isspace((unsigned char)raw[n - 1])) {
        n--;
    }
    if (n != 8) {
        return -1;
    }
    for (size_t i = 0; i < 8; i++) {
        unsigned char ch = (unsigned char)raw[i];
        if (!isalnum(ch)) {
            return -1;
        }
        out[i] = (char)toupper(ch);
    }
    out[8] = '\0';
    return 0;
}

static const char*
resolve_confirm_tool_name(const char* action_type)
{
    if (!action_type) {
        return NULL;
    }
    if (strcmp(action_type, "daily_expense") == 0) {
        return "confirm_proposed_expense";
    }
    if (strcmp(action_type, "transfer") == 0) {
        return "confirm_proposed_transfer";
    }
    if (strcmp(action_type, "transaction") == 0) {
        return "confirm_proposed_transaction";
    }
    return NULL;
}

static csilk_json_t*
clone_json_object(const csilk_json_t* src)
{
    if (!src || !csilk_json_is_object(src)) {
        return NULL;
    }
    csilk_json_t* dst = csilk_json_object();
    if (!dst) {
        return NULL;
    }
    size_t n = csilk_json_object_size(src);
    for (size_t i = 0; i < n; i++) {
        const char*         k = csilk_json_object_key(src, i);
        const csilk_json_t* v = csilk_json_object_val(src, i);
        if (k && v) {
            csilk_json_add_object(dst, k, csilk_json_copy((csilk_json_t*)v));
        }
    }
    return dst;
}

static char*
format_confirm_reply(const char* action_type, const csilk_json_t* args)
{
    char        amt_buf[64] = "0.00";
    const char* amt = db_get_decimal_str(args, "amount", amt_buf, sizeof(amt_buf));
    if (!amt || !amt[0]) {
        amt = "0.00";
    }
    char* reply = (char*)malloc(256);
    if (!reply) {
        return NULL;
    }
    if (strcmp(action_type, "daily_expense") == 0) {
        const char* t = csilk_json_get_string(args, "type");
        bool        is_inc = (t && strcmp(t, "income") == 0);
        snprintf(reply,
                 256,
                 "已记账：%s ¥%s，已写入账本并同步账户余额。",
                 is_inc ? "收入" : "支出",
                 amt);
    } else if (strcmp(action_type, "transfer") == 0) {
        snprintf(reply, 256, "已记账：转账 ¥%s，双方账户余额已同步更新。", amt);
    } else {
        const char* tx_t = csilk_json_get_string(args, "transaction_type");
        snprintf(reply,
                 256,
                 "已记账：%s 交易（金额 %s），资产持仓与关联账户余额已同步更新。",
                 (tx_t && tx_t[0]) ? tx_t : "投资",
                 amt);
    }
    return reply;
}

int
im_bot_usecase_set_binding_scope(csilk_db_pool_t*       pool,
                                 int64_t     user_id,
                                 const char* platform,
                                 const char* im_user_id,
                                 const char* scope,
                                 int*        out_code,
                                 char*       err,
                                 size_t      err_cap)
{
    if (out_code) {
        *out_code = 0;
    }
    set_err(err, err_cap, "");
    if (!pool || user_id <= 0 || !im_bot_platform_is_valid(platform) || !im_user_id ||
        !im_user_id[0] || !im_bot_scope_is_valid(scope)) {
        if (out_code) {
            *out_code = 1002;
        }
        set_err(err, err_cap, "参数无效：platform 或 scope 不合法");
        return -1;
    }
    int rc = mf_im_bot_repo_set_scope(pool, user_id, platform, im_user_id, scope);
    if (rc == -3) {
        if (out_code) {
            *out_code = 1003;
        }
        set_err(err, err_cap, "未找到对应的 IM 绑定记录");
        return -1;
    }
    if (rc != 0) {
        if (out_code) {
            *out_code = 500;
        }
        set_err(err, err_cap, "更新 IM 绑定能力档失败");
        return -1;
    }
    return 0;
}

int
im_bot_usecase_confirm_action(csilk_db_pool_t*               pool,
                              int64_t             user_id,
                              const char*         platform_opt,
                              const char*         im_user_id_opt,
                              int64_t             session_id_opt,
                              const char*         confirm_code,
                              const csilk_json_t* overrides_opt,
                              bool                require_binding_confirm,
                              char**              out_reply,
                              int64_t*            out_record_id,
                              int*                out_code,
                              char*               err,
                              size_t              err_cap)
{
    if (out_reply) {
        *out_reply = NULL;
    }
    if (out_record_id) {
        *out_record_id = 0;
    }
    if (out_code) {
        *out_code = 0;
    }
    set_err(err, err_cap, "");

    char code_upper[16] = {0};
    if (!pool || user_id <= 0 || normalize_confirm_code(confirm_code, code_upper, sizeof(code_upper)) != 0) {
        if (out_code) {
            *out_code = 1002;
        }
        set_err(err, err_cap, "确认码格式无效（应为 8 位字母数字）");
        return -1;
    }

    csilk_db_pool_t* db_pool = pool;
    if (require_binding_confirm) {
        char    scope[32] = {0};
        int64_t bound =
            mf_im_bot_repo_lookup(db_pool, platform_opt, im_user_id_opt, scope, sizeof(scope));
        if (bound != user_id || strcmp(scope, "query+confirm") != 0) {
            if (out_code) {
                *out_code = 1004;
            }
            set_err(err, err_cap, "该 IM 绑定未开启记账能力");
            return -1;
        }
    }

    csilk_json_t* draft = mf_im_bot_pending_action_get_v2(
        db_pool, code_upper, user_id, platform_opt, im_user_id_opt, session_id_opt, (int64_t)time(NULL));
    if (!draft) {
        if (out_code) {
            *out_code = 1004;
        }
        set_err(err, err_cap, "确认码无效、已过期或已使用");
        return -1;
    }

    const char* at_ptr = csilk_json_get_string(draft, "action_type");
    const char* tok_ptr = csilk_json_get_string(draft, "draft_token");
    const char* args_ptr = csilk_json_get_string(draft, "args_json");
    int64_t     draft_sid = db_get_int(draft, "session_id");
    int64_t     draft_lid = db_get_int(draft, "ledger_id");

    char        action_type[32] = {0};
    char        orig_token[600] = {0};
    char*       args_str = NULL;
    if (at_ptr) {
        snprintf(action_type, sizeof(action_type), "%s", at_ptr);
    }
    if (tok_ptr) {
        snprintf(orig_token, sizeof(orig_token), "%s", tok_ptr);
    }
    if (args_ptr) {
        args_str = strdup(args_ptr);
    }
    csilk_json_free(draft);

    const char* confirm_tool = resolve_confirm_tool_name(action_type);
    if (!confirm_tool || !orig_token[0] || !args_str || draft_sid <= 0) {
        free(args_str);
        if (out_code) {
            *out_code = 1004;
        }
        set_err(err, err_cap, "不支持的确认草案类型");
        return -1;
    }

    int64_t eff_lid = draft_lid > 0 ? draft_lid : ledger_get_default(db_pool, user_id);
    char    role[32] = {0};
    if (eff_lid <= 0 || !ledger_get_user_role(db_pool, eff_lid, user_id, role, sizeof(role)) ||
        (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
        free(args_str);
        if (out_code) {
            *out_code = 1004;
        }
        set_err(err, err_cap, "目标账本无编辑权限");
        return -1;
    }

    csilk_json_t* orig_args = csilk_json_parse(args_str);
    free(args_str);
    if (!orig_args || !csilk_json_is_object(orig_args)) {
        if (orig_args) {
            csilk_json_free(orig_args);
        }
        if (out_code) {
            *out_code = 1004;
        }
        set_err(err, err_cap, "草案参数损坏");
        return -1;
    }

    bool          has_overrides = overrides_opt && csilk_json_is_object(overrides_opt) &&
                         csilk_json_object_size(overrides_opt) > 0;
    csilk_json_t* norm_ov = NULL;
    if (has_overrides) {
        if (im_pending_validate_overrides(action_type, overrides_opt, &norm_ov, err, err_cap) != 0) {
            csilk_json_free(orig_args);
            if (out_code) {
                *out_code = 1002;
            }
            return -1;
        }
    }
    csilk_json_t* exec_args =
        has_overrides ? im_pending_merge_args_with_overrides(orig_args, norm_ov)
                      : clone_json_object(orig_args);
    if (norm_ov) {
        csilk_json_free(norm_ov);
    }
    if (!exec_args) {
        csilk_json_free(orig_args);
        if (out_code) {
            *out_code = 500;
        }
        set_err(err, err_cap, "构建确认参数失败");
        return -1;
    }

    db_tx_scope_t tx;
    if (db_tx_scope_begin(db_pool, "im_confirm_action", &tx) != 0) {
        csilk_json_free(orig_args);
        csilk_json_free(exec_args);
        if (out_code) {
            *out_code = 500;
        }
        set_err(err, err_cap, "开启数据库事务失败");
        return -1;
    }

    /* 先在事务内原子消费 im_pending_actions，防止并发确认双花；后续任一步失败均整事务回滚。 */
    if (mf_im_bot_pending_action_consume_v2(db_pool, code_upper, user_id, draft_sid) != 0) {
        db_tx_scope_rollback(db_pool, &tx);
        csilk_json_free(orig_args);
        csilk_json_free(exec_args);
        if (out_code) {
            *out_code = 1004;
        }
        set_err(err, err_cap, "确认码已被消费或已失效");
        return -1;
    }

    if (has_overrides) {
        ai_confirmation_status_t vst = ai_confirmation_verify_and_consume(
            user_id, draft_sid, confirm_tool, orig_args, orig_token);
        if (vst != AI_CONFIRM_OK) {
            db_tx_scope_rollback(db_pool, &tx);
            csilk_json_free(orig_args);
            csilk_json_free(exec_args);
            if (out_code) {
                *out_code = 1004;
            }
            set_err(err, err_cap, ai_confirmation_strerror(vst));
            return -1;
        }
        char* fresh_tok = ai_confirmation_create_bound_token(
            user_id, draft_sid, confirm_tool, exec_args, AI_RISK_HIGH, 60);
        if (!fresh_tok) {
            db_tx_scope_rollback(db_pool, &tx);
            csilk_json_free(orig_args);
            csilk_json_free(exec_args);
            if (out_code) {
                *out_code = 500;
            }
            set_err(err, err_cap, "签发重签确认令牌失败");
            return -1;
        }
        csilk_json_add_string(exec_args, "draft_token", fresh_tok);
        free(fresh_tok);
    } else {
        csilk_json_add_string(exec_args, "draft_token", orig_token);
    }
    csilk_json_free(orig_args);

    ai_tool_context_t* ctx = ai_tool_context_create(db_pool, user_id, draft_sid, NULL);
    if (!ctx) {
        db_tx_scope_rollback(db_pool, &tx);
        csilk_json_free(exec_args);
        if (out_code) {
            *out_code = 500;
        }
        set_err(err, err_cap, "创建执行上下文失败");
        return -1;
    }
    csilk_json_add_int(ctx->metadata, "ledger_id", eff_lid);
    if (draft_lid > 0) {
        csilk_json_add_bool(ctx->metadata, "ledger_id_explicit", true);
    }

    char* result = ai_tool_dispatch_parsed(ctx, confirm_tool, exec_args);
    ai_tool_context_free(ctx);

    csilk_json_t* parsed = result ? csilk_json_parse(result) : NULL;
    free(result);
    if (!parsed || !csilk_json_get_bool(parsed, "success")) {
        const char* em = parsed ? csilk_json_get_string(parsed, "error") : NULL;
        int         tc = parsed ? (int)csilk_json_as_int64(csilk_json_get(parsed, "code"), 0) : 0;
        db_tx_scope_rollback(db_pool, &tx);
        if (out_code) {
            *out_code = tc ? tc : 1004;
        }
        set_err(err, err_cap, (em && em[0]) ? em : "确认执行失败或草案已过期");
        if (parsed) {
            csilk_json_free(parsed);
        }
        csilk_json_free(exec_args);
        return -1;
    }

    if (db_tx_scope_commit(db_pool, &tx) != 0) {
        db_tx_scope_rollback(db_pool, &tx);
        csilk_json_free(parsed);
        csilk_json_free(exec_args);
        if (out_code) {
            *out_code = 500;
        }
        set_err(err, err_cap, "提交事务失败");
        return -1;
    }

    if (out_record_id) {
        *out_record_id = csilk_json_as_int64(csilk_json_get(parsed, "id"), 0);
    }
    csilk_json_free(parsed);

    ai_usecase_mark_action_executed(db_pool, user_id, orig_token);
    if (out_reply) {
        *out_reply = format_confirm_reply(action_type, exec_args);
    }
    csilk_json_free(exec_args);
    return 0;
}

int
im_bot_usecase_cancel_action(csilk_db_pool_t*       pool,
                             int64_t     user_id,
                             const char* platform_opt,
                             const char* im_user_id_opt,
                             const char* confirm_code,
                             int*        out_code,
                             char*       err,
                             size_t      err_cap)
{
    if (out_code) {
        *out_code = 0;
    }
    set_err(err, err_cap, "");

    char code_upper[16] = {0};
    if (!pool || user_id <= 0 || normalize_confirm_code(confirm_code, code_upper, sizeof(code_upper)) != 0) {
        if (out_code) {
            *out_code = 1002;
        }
        set_err(err, err_cap, "确认码格式无效（应为 8 位字母数字）");
        return -1;
    }

    csilk_db_pool_t* db_pool = pool;
    csilk_json_t*    draft = mf_im_bot_pending_action_get_v2(
        db_pool, code_upper, user_id, platform_opt, im_user_id_opt, 0, (int64_t)time(NULL));
    if (!draft) {
        if (out_code) {
            *out_code = 1004;
        }
        set_err(err, err_cap, "待确认草案不存在、已过期或已处理");
        return -1;
    }

    const char* at_ptr = csilk_json_get_string(draft, "action_type");
    const char* tok_ptr = csilk_json_get_string(draft, "draft_token");
    const char* args_ptr = csilk_json_get_string(draft, "args_json");
    int64_t     draft_sid = db_get_int(draft, "session_id");
    char        action_type[32] = {0};
    char        orig_token[600] = {0};
    char*       args_str = args_ptr ? strdup(args_ptr) : NULL;
    if (at_ptr) {
        snprintf(action_type, sizeof(action_type), "%s", at_ptr);
    }
    if (tok_ptr) {
        snprintf(orig_token, sizeof(orig_token), "%s", tok_ptr);
    }
    csilk_json_free(draft);

    int rc = mf_im_bot_pending_action_cancel(db_pool, code_upper, user_id, platform_opt, im_user_id_opt);
    if (rc == -3) {
        free(args_str);
        if (out_code) {
            *out_code = 1004;
        }
        set_err(err, err_cap, "待确认草案已被处理");
        return -1;
    }
    if (rc != 0) {
        free(args_str);
        if (out_code) {
            *out_code = 500;
        }
        set_err(err, err_cap, "取消草案失败");
        return -1;
    }

    const char* confirm_tool = resolve_confirm_tool_name(action_type);
    if (confirm_tool && orig_token[0] && args_str && draft_sid > 0) {
        csilk_json_t* orig_args = csilk_json_parse(args_str);
        if (orig_args) {
            (void)ai_confirmation_verify_and_consume(
                user_id, draft_sid, confirm_tool, orig_args, orig_token);
            csilk_json_free(orig_args);
        }
    }
    free(args_str);
    return 0;
}
