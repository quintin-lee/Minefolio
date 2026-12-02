#include "services/ai/tools/memory_tool.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "services/ai/memory/user_memory.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <string.h>

#define AI_USER_MEMORY_MAX_PER_USER 100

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
    if (kind && !ai_user_memory_validate_kind(kind)) {
        return ai_tool_json_error("invalid kind, expected profile|preference|rule|fact", 1002);
    }

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    csilk_json_t* rows = mf_ai_memory_repo_list(ctx->pool, ctx->user_id, ledger_id, false, kind);
    if (!rows) {
        return ai_tool_json_error("查询用户长期记忆失败", 500);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "total", (double)csilk_json_array_size(rows));
    csilk_json_add_array(res, "memories", rows);
    return ai_tool_json_serialize_free(res);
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
    bool        pinned = args ? csilk_json_get_bool(args, "pinned") : false;

    if (!kind || !ai_user_memory_validate_kind(kind)) {
        return ai_tool_json_error("kind must be profile, preference, rule, or fact", 1002);
    }

    char clean_content[512];
    ai_user_memory_sanitize_text(
        raw_content ? raw_content : "", clean_content, sizeof(clean_content));
    if (!clean_content[0]) {
        return ai_tool_json_error("content cannot be empty", 1002);
    }

    char clean_title[128];
    ai_user_memory_sanitize_text(raw_title ? raw_title : "", clean_title, sizeof(clean_title));

    char norm_key[72];
    ai_user_memory_normalize_key(
        raw_key, clean_title[0] ? clean_title : clean_content, norm_key, sizeof(norm_key));

    int64_t eff_ledger_id = 0;
    if (scope && strcmp(scope, "ledger") == 0) {
        eff_ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    } else if (args && db_get_int(args, "ledger_id") > 0) {
        eff_ledger_id = db_get_int(args, "ledger_id");
    }

    /* 检查新增数量上限（按相同 memory_key 覆盖更新不受限制） */
    csilk_json_t* existing =
        mf_ai_memory_repo_list(ctx->pool, ctx->user_id, eff_ledger_id, true, NULL);
    bool will_update = false;
    if (existing && csilk_json_is_array(existing)) {
        size_t n = csilk_json_array_size(existing);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* row = csilk_json_array_get(existing, i);
            const char*         ek = csilk_json_get_string(row, "memory_key");
            int64_t             elid = db_get_int(row, "ledger_id");
            if (elid == eff_ledger_id && ek && strcmp(ek, norm_key) == 0) {
                will_update = true;
                break;
            }
        }
        csilk_json_free(existing);
    } else if (existing) {
        csilk_json_free(existing);
    }

    if (!will_update &&
        mf_ai_memory_repo_count(ctx->pool, ctx->user_id) >= AI_USER_MEMORY_MAX_PER_USER) {
        return ai_tool_json_error("用户长期记忆数量已达上限（100条），请先清理旧记忆", 1004);
    }

    int64_t mem_id = 0;
    if (mf_ai_memory_repo_upsert(ctx->pool,
                                 ctx->user_id,
                                 eff_ledger_id,
                                 kind,
                                 norm_key,
                                 clean_title,
                                 clean_content,
                                 "ai",
                                 pinned ? 1 : 0,
                                 1,
                                 &mem_id) != 0 ||
        mem_id <= 0) {
        return ai_tool_json_error("保存长期记忆失败", 500);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_bool(res, "memory_saved", true);
    csilk_json_add_bool(res, "undoable", true);
    csilk_json_add_number(res, "id", (double)mem_id);
    csilk_json_add_number(res, "ledger_id", (double)eff_ledger_id);
    csilk_json_add_string(res, "kind", kind);
    csilk_json_add_string(res, "memory_key", norm_key);
    csilk_json_add_string(res, "title", clean_title);
    csilk_json_add_string(res, "content", clean_content);
    csilk_json_add_string(res, "message", "已记住该财务偏好，后续对话将自动生效");
    return ai_tool_json_serialize_free(res);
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

    int64_t     mem_id = args ? db_get_int(args, "memory_id") : 0;
    const char* raw_key = args ? csilk_json_get_string(args, "memory_key") : NULL;
    int64_t     ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);

    if (mem_id > 0) {
        if (mf_ai_memory_repo_delete(ctx->pool, ctx->user_id, mem_id) != 0) {
            return ai_tool_json_error("记忆条目不存在或无权限", 1003);
        }
    } else if (raw_key && raw_key[0]) {
        char norm_key[72];
        ai_user_memory_normalize_key(raw_key, NULL, norm_key, sizeof(norm_key));
        int64_t did = 0;
        if (mf_ai_memory_repo_delete_by_key(ctx->pool, ctx->user_id, ledger_id, norm_key, &did) !=
            0) {
            if (ledger_id <= 0 ||
                mf_ai_memory_repo_delete_by_key(ctx->pool, ctx->user_id, 0, norm_key, &did) != 0) {
                return ai_tool_json_error("未找到对应的 memory_key", 1003);
            }
        }
        mem_id = did;
    } else {
        return ai_tool_json_error("请提供 memory_id 或 memory_key", 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_bool(res, "memory_deleted", true);
    csilk_json_add_number(res, "id", (double)mem_id);
    csilk_json_add_string(res, "message", "已删除该条财务记忆");
    return ai_tool_json_serialize_free(res);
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
     .param_count = 6,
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
                    "memory_key", "string", "可选幂等键（英文 slug，如 default_food_account）"),
                AI_TOOL_PARAM_ENUM("scope",
                                   "作用域：global(全局, 默认) 或 ledger(当前账本)",
                                   false,
                                   "global",
                                   "ledger"),
                AI_TOOL_PARAM("pinned", "boolean", "是否置顶优先注入，默认 false"),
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
