#include "services/ai/tools/memory_tool.h"
#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "services/ai/memory/user_memory.h"
#include "services/ai/model/vision.h"
#include "services/ai/tools/mask.h"
#include "services/ai/tools/tool_helpers.h"
#include "services/ai/tools/tool_spec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static csilk_json_t*
clone_scrubbed_value(const csilk_json_t* src)
{
    if (!src) {
        return NULL;
    }
    if (csilk_json_is_array(src)) {
        csilk_json_t* arr = csilk_json_array();
        if (!arr) {
            return NULL;
        }
        size_t n = csilk_json_array_size(src);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* item = csilk_json_array_get(src, i);
            csilk_json_t* child = (csilk_json_is_object(item) || csilk_json_is_array(item))
                                      ? clone_scrubbed_value(item)
                                      : csilk_json_copy(item);
            if (child) {
                csilk_json_array_append(arr, child);
            }
        }
        return arr;
    }
    if (!csilk_json_is_object(src)) {
        return csilk_json_copy(src);
    }

    csilk_json_t* obj = csilk_json_object();
    if (!obj) {
        return NULL;
    }
    size_t n = csilk_json_object_size(src);
    for (size_t i = 0; i < n; i++) {
        const char*         k = csilk_json_object_key(src, i);
        const csilk_json_t* v = csilk_json_object_val(src, i);
        if (!k || !v) {
            continue;
        }
        if (csilk_json_is_object(v)) {
            csilk_json_t* child = clone_scrubbed_value(v);
            if (child) {
                csilk_json_add_object(obj, k, child);
            }
        } else if (csilk_json_is_array(v)) {
            csilk_json_t* child = clone_scrubbed_value(v);
            if (child) {
                csilk_json_add_array(obj, k, child);
            }
        } else if (csilk_json_is_string(v)) {
            const char* raw = csilk_json_string_value(v);
            if (raw && raw[0] && (strcmp(k, "title") == 0 || strcmp(k, "content") == 0)) {
                char* scrubbed = ai_vision_sanitize_output_text(raw, AI_PRIVACY_RATIO_ONLY);
                if (scrubbed) {
                    csilk_json_add_string(obj, k, scrubbed);
                    free(scrubbed);
                } else {
                    char buf[512];
                    ai_mask_pii_text(raw, buf, sizeof(buf));
                    csilk_json_add_string(obj, k, buf);
                }
            } else {
                csilk_json_add_string(obj, k, raw ? raw : "");
            }
        } else if (csilk_json_is_bool(v)) {
            csilk_json_add_bool(obj, k, csilk_json_bool_value(v));
        } else if (csilk_json_is_number(v)) {
            double  d = csilk_json_number_value(v);
            int64_t iv = csilk_json_int_value(v);
            if ((double)iv == d) {
                csilk_json_add_int(obj, k, iv);
            } else {
                csilk_json_add_number(obj, k, d);
            }
        } else if (csilk_json_is_null(v)) {
            csilk_json_add_null(obj, k);
        }
    }
    return obj;
}

static char*
serialize_with_privacy(csilk_json_t* obj, ai_privacy_mode_t mode)
{
    if (!obj) {
        return ai_tool_json_error("internal error", 0);
    }
    if (mode != AI_PRIVACY_RATIO_ONLY) {
        return ai_tool_json_serialize_free(obj);
    }
    csilk_json_t* scrubbed = clone_scrubbed_value(obj);
    csilk_json_free(obj);
    return ai_tool_json_serialize_free(scrubbed);
}

static char*
exec_list_user_memories(const ai_tool_t*         tool,
                        const ai_tool_context_t* ctx,
                        const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* kind = args ? csilk_json_get_string(args, "kind") : NULL;
    if (kind && !kind[0]) {
        kind = NULL;
    }

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    csilk_json_t* res = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_list(ctx->pool,
                               ctx->user_id,
                               ledger_id,
                               kind,
                               "active",
                               NULL,
                               false,
                               false,
                               &res,
                               &code,
                               msg,
                               sizeof(msg)) != 0) {
        return ai_tool_json_error(msg[0] ? msg : "查询用户长期记忆失败", code);
    }

    ai_privacy_mode_t mode = ai_tool_effective_privacy_mode(ctx);
    return serialize_with_privacy(res, mode);
}

static char*
exec_save_user_memory(const ai_tool_t* tool, const ai_tool_context_t* ctx, const csilk_json_t* args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* kind = args ? csilk_json_get_string(args, "kind") : NULL;
    const char* raw_content = args ? csilk_json_get_string(args, "content") : NULL;
    const char* raw_title = args ? csilk_json_get_string(args, "title") : NULL;
    const char* raw_key = args ? csilk_json_get_string(args, "memory_key") : NULL;
    const char* scope = args ? csilk_json_get_string(args, "scope") : NULL;
    const char* expires_at = args ? csilk_json_get_string(args, "expires_at") : NULL;

    int pinned = -1;
    if (args && csilk_json_get(args, "pinned")) {
        pinned = csilk_json_get_bool(args, "pinned") ? 1 : 0;
    }

    int64_t eff_ledger_id = 0;
    if (scope && strcmp(scope, "ledger") == 0) {
        eff_ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    } else if (args && db_get_int(args, "ledger_id") > 0) {
        eff_ledger_id = db_get_int(args, "ledger_id");
    }

    ai_privacy_mode_t mode = ai_tool_effective_privacy_mode(ctx);

    mf_memory_save_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = eff_ledger_id,
        .kind = kind,
        .memory_key = raw_key,
        .title = raw_title,
        .content = raw_content,
        .source = "ai",
        .pinned = pinned,
        .enabled = 1,
        .locked = 0,
        .expires_at = expires_at,
        .source_session_id = ctx->session_id,
        .privacy_mode = (int)mode,
    };

    csilk_json_t* saved = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_save(ctx->pool, &cmd, &saved, &code, msg, sizeof(msg)) != 0) {
        return ai_tool_json_error(msg[0] ? msg : "保存长期记忆失败", code);
    }

    csilk_json_add_bool(saved, "success", true);
    csilk_json_add_bool(saved, "memory_saved", true);
    csilk_json_add_bool(saved, "undoable", true);
    csilk_json_add_string(saved, "message", "已记住该财务偏好，后续对话将自动生效");
    return serialize_with_privacy(saved, mode);
}

static char*
exec_delete_user_memory(const ai_tool_t*         tool,
                        const ai_tool_context_t* ctx,
                        const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t       mem_id = args ? db_get_int(args, "memory_id") : 0;
    const char*   raw_key = args ? csilk_json_get_string(args, "memory_key") : NULL;
    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int           code = 0;
    char          msg[256] = {0};
    csilk_json_t* prev_snapshot = NULL;

    if (mem_id > 0) {
        if (mf_memory_usecase_delete_ex(ctx->pool,
                                        ctx->user_id,
                                        mem_id,
                                        true,
                                        &prev_snapshot,
                                        &code,
                                        msg,
                                        sizeof(msg)) != 0) {
            return ai_tool_json_error(msg[0] ? msg : "记忆条目不存在或无权限", code);
        }
    } else if (raw_key && raw_key[0]) {
        if (mf_memory_usecase_delete_by_key_ex(ctx->pool,
                                               ctx->user_id,
                                               ledger_id,
                                               raw_key,
                                               true,
                                               &mem_id,
                                               &prev_snapshot,
                                               &code,
                                               msg,
                                               sizeof(msg)) != 0) {
            return ai_tool_json_error(msg[0] ? msg : "未找到对应的 memory_key", code);
        }
    } else {
        return ai_tool_json_error("请提供 memory_id 或 memory_key", 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_bool(res, "memory_deleted", true);
    csilk_json_add_bool(res, "undoable", true);
    csilk_json_add_number(res, "id", (double)mem_id);
    csilk_json_add_string(res, "message", "已删除该条财务记忆");
    if (prev_snapshot) {
        csilk_json_add_object(res, "previous", prev_snapshot);
    }
    return serialize_with_privacy(res, ai_tool_effective_privacy_mode(ctx));
}

static const ai_tool_spec_t s_memory_tool_specs[] = {
    {
     .name = "list_user_memories",
     .description = "查看当前用户已保存的跨会话长期财务记忆（画像、记账偏好、风控规则、事实）",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_list_user_memories,
     .param_count = 2,
     .params =
            {
                AI_TOOL_PARAM_ENUM("kind",
                                   "可选分类筛选：profile, preference, rule, fact",
                                   false,
                                   "profile",
                                   "preference",
                                   "rule",
                                   "fact"),
                AI_TOOL_PARAM("ledger_id", "integer", "可选账本 ID"),
            }, },
    {
     .name = "save_user_memory",
     .description =
            "将用户在对话中表达的长期财务画像、默认账户/"
            "分类偏好、风控阈值或个人财务规则持久化保存；"
            "同 memory_key 会自动覆盖更新，无需用户点卡片确认，前端会自动显示可撤销轻提示",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_LOW,
     .is_mutation = true,
     .ratio_only_allowed = true,
     .requires_id = false,
     .execute = exec_save_user_memory,
     .param_count = 7,
     .params =
            {
                AI_TOOL_PARAM_ENUM(
                    "kind",
                    "记忆类型：profile(画像), preference(偏好), rule(规则), fact(事实)",
                    true,
                    "profile",
                    "preference",
                    "rule",
                    "fact"),
                AI_TOOL_PARAM_REQ(
                    "content", "string", "具体规则或偏好内容（简洁明确，不超过 200 字）"),
                AI_TOOL_PARAM("title", "string", "简短标题（如 默认餐饮账户、保守风控偏好）"),
                AI_TOOL_PARAM(
                    "memory_key",
                    "string",
                    "可选幂等键（建议用 profile.*/pref.*/rule.*/fact.*；更新旧记忆时复用已有 key）"),
                AI_TOOL_PARAM_ENUM("scope",
                                   "作用域：global(全局, 默认) 或 ledger(当前账本)",
                                   false,
                                   "global",
                                   "ledger"),
                AI_TOOL_PARAM("pinned", "boolean", "是否置顶优先注入，默认 false"),
                AI_TOOL_PARAM("expires_at",
                              "string",
                              "可选过期日期（YYYY-MM-DD，仅用于阶段性事实或临时计划）"),
            }, },
    {
     .name = "delete_user_memory",
     .description = "删除用户明确要求遗忘或作废的长期财务记忆条目",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_LOW,
     .is_mutation = true,
     .ratio_only_allowed = true,
     .requires_id = false,
     .execute = exec_delete_user_memory,
     .param_count = 3,
     .params =
            {
                AI_TOOL_PARAM("memory_id", "integer", "记忆条目 ID"),
                AI_TOOL_PARAM("memory_key", "string", "记忆幂等键"),
                AI_TOOL_PARAM("ledger_id", "integer", "可选账本 ID"),
            }, },
};

void
ai_tool_memory_register_all(void)
{
    ai_tool_register_specs(s_memory_tool_specs,
                           sizeof(s_memory_tool_specs) / sizeof(s_memory_tool_specs[0]));
}
