#include "services/ai/tools/metadata_tool_write.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/category/usecases.h"
#include "application/tag/usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include <string.h>

static char*
exec_propose_create_category(const ai_tool_t*         tool,
                             const ai_tool_context_t* ctx,
                             const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* name = args ? csilk_json_get_string(args, "name") : NULL;
    if (!name || !name[0]) {
        return ai_tool_json_error("分类名称不能为空", 1002);
    }

    const char* type = args ? csilk_json_get_string(args, "type") : NULL;
    if (!type || !type[0]) {
        type = "expense";
    }
    int64_t     parent_id = args ? db_get_int(args, "parent_id") : 0;
    const char* asset_type = args ? csilk_json_get_string(args, "asset_type") : NULL;
    if (!asset_type || !asset_type[0]) {
        asset_type = "cash";
    }
    const char* currency = args ? csilk_json_get_string(args, "currency") : NULL;
    if (!currency || !currency[0]) {
        currency = "CNY";
    }
    const char* icon = args ? csilk_json_get_string(args, "icon") : NULL;
    int64_t     ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);
    if (ledger_id > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(
                (csilk_db_pool_t*)ctx->pool, ledger_id, ctx->user_id, role, sizeof(role)) ||
            (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
            return ai_tool_json_error("Forbidden: editor permission required", 1004);
        }
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_string(proposed_args, "name", name);
    csilk_json_add_string(proposed_args, "type", type);
    csilk_json_add_number(proposed_args, "parent_id", (double)parent_id);
    csilk_json_add_string(proposed_args, "asset_type", asset_type);
    csilk_json_add_string(proposed_args, "currency", currency);
    csilk_json_add_string(proposed_args, "icon", icon ? icon : "");
    csilk_json_add_number(proposed_args, "ledger_id", (double)ledger_id);

    char* out = ai_tool_propose_finalize(
        ctx, "create_category", "confirm_proposed_category", AI_RISK_MEDIUM, proposed_args, NULL);
    csilk_json_free(proposed_args);
    return out;
}

static char*
exec_confirm_proposed_category(const ai_tool_t*         tool,
                               const ai_tool_context_t* ctx,
                               const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_category", args);
    if (verr) {
        return verr;
    }

    const char* name = args ? csilk_json_get_string(args, "name") : NULL;
    const char* type = args ? csilk_json_get_string(args, "type") : "expense";
    int64_t     parent_id = args ? db_get_int(args, "parent_id") : 0;
    const char* asset_type = args ? csilk_json_get_string(args, "asset_type") : "cash";
    const char* currency = args ? csilk_json_get_string(args, "currency") : "CNY";
    const char* icon = args ? csilk_json_get_string(args, "icon") : "";
    int64_t     ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);

    if (ledger_id > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(
                (csilk_db_pool_t*)ctx->pool, ledger_id, ctx->user_id, role, sizeof(role)) ||
            (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
            return ai_tool_json_error("Forbidden: editor permission required", 1004);
        }
    }

    create_category_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = ledger_id,
        .name = name,
        .parent_id = parent_id,
        .type = (type && type[0]) ? type : "expense",
        .asset_type = (asset_type && asset_type[0]) ? asset_type : "cash",
        .currency = (currency && currency[0]) ? currency : "CNY",
        .icon = icon ? icon : "",
        .sort_order = 0,
    };
    int64_t                   new_id = 0;
    category_usecase_result_t cres = {0};
    int                       rc = category_usecase_create(ctx->pool, &cmd, &new_id, &cres);
    if (rc != 0 || cres.code != 0 || new_id <= 0) {
        return ai_tool_json_error(cres.message[0] ? cres.message : "创建分类失败",
                                  cres.code ? cres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)new_id);
    csilk_json_add_string(res, "name", name ? name : "");
    csilk_json_add_string(res, "type", cmd.type);
    csilk_json_add_string(res, "message", "分类创建成功");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_create_tag(const ai_tool_t*         tool,
                        const ai_tool_context_t* ctx,
                        const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* name = args ? csilk_json_get_string(args, "name") : NULL;
    if (!name || !name[0]) {
        return ai_tool_json_error("标签名称不能为空", 1002);
    }
    const char* color = args ? csilk_json_get_string(args, "color") : NULL;
    if (!color || !color[0]) {
        color = "#3b82f6";
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_string(proposed_args, "name", name);
    csilk_json_add_string(proposed_args, "color", color);

    char* out = ai_tool_propose_finalize(
        ctx, "create_tag", "confirm_proposed_tag", AI_RISK_MEDIUM, proposed_args, NULL);
    csilk_json_free(proposed_args);
    return out;
}

static char*
exec_confirm_proposed_tag(const ai_tool_t*         tool,
                          const ai_tool_context_t* ctx,
                          const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_tag", args);
    if (verr) {
        return verr;
    }

    const char*      name = args ? csilk_json_get_string(args, "name") : NULL;
    const char*      color = args ? csilk_json_get_string(args, "color") : "#3b82f6";
    create_tag_cmd_t cmd = {
        .user_id = ctx->user_id,
        .name = name,
        .color = (color && color[0]) ? color : "#3b82f6",
    };
    int64_t              new_id = 0;
    tag_usecase_result_t tres = {0};
    int                  rc = tag_usecase_create(ctx->pool, &cmd, &new_id, &tres);
    if (rc != 0 || tres.code != 0 || new_id <= 0) {
        return ai_tool_json_error(tres.message[0] ? tres.message
                                                  : "创建标签失败（可能已存在同名标签）",
                                  tres.code ? tres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)new_id);
    csilk_json_add_string(res, "name", name ? name : "");
    csilk_json_add_string(res, "color", cmd.color);
    csilk_json_add_string(res, "message", "标签创建成功");
    return ai_tool_json_serialize_free(res);
}

static const ai_tool_spec_t s_metadata_write_specs[] = {
    {
     .name = "propose_create_category",
     .description = "拟创建新的收支或资产分类，生成防篡改确认草案；成功后须输出 ```action 卡片"
                       "（action_type: create_category）由用户确认后入库",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_MEDIUM,
     .is_mutation = true,
     .ratio_only_allowed = true,
     .requires_id = true,
     .execute = exec_propose_create_category,
     .param_count = 7,
     .params =
            {
                AI_TOOL_PARAM_REQ("name", "string", "分类名称"),
                AI_TOOL_PARAM_ENUM("type",
                                   "分类类型，默认 expense",
                                   false,
                                   "expense",
                                   "income",
                                   "asset",
                                   "transaction"),
                AI_TOOL_PARAM("parent_id", "integer", "可选父分类 ID"),
                AI_TOOL_PARAM("asset_type", "string", "资产子类型（type=asset 时有效），默认 cash"),
                AI_TOOL_PARAM("currency", "string", "默认币种，默认 CNY"),
                AI_TOOL_PARAM("icon", "string", "可选图标名称"),
                AI_TOOL_PARAM("ledger_id", "integer", "可选账本 ID"),
            }, },
    {
     .name = "confirm_proposed_category",
     .description = "用户确认创建分类，校验确认令牌后入库",
     .action_type = "create_category",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .ratio_only_allowed = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_category,
     .param_count = 8,
     .params =
            {
                AI_TOOL_PARAM_REQ("name", "string", "分类名称"),
                AI_TOOL_PARAM("type", "string", "分类类型"),
                AI_TOOL_PARAM("parent_id", "integer", "父分类 ID"),
                AI_TOOL_PARAM("asset_type", "string", "资产子类型"),
                AI_TOOL_PARAM("currency", "string", "币种"),
                AI_TOOL_PARAM("icon", "string", "图标"),
                AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
    {
     .name = "propose_create_tag",
     .description = "拟创建新的消费标签，生成防篡改确认草案；成功后须输出 ```action 卡片"
                       "（action_type: create_tag）由用户确认后入库",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_MEDIUM,
     .is_mutation = true,
     .ratio_only_allowed = true,
     .requires_id = true,
     .execute = exec_propose_create_tag,
     .param_count = 2,
     .params =
            {
                AI_TOOL_PARAM_REQ("name", "string", "标签名称"),
                AI_TOOL_PARAM("color", "string", "标签十六进制颜色，如 #3b82f6"),
            }, },
    {
     .name = "confirm_proposed_tag",
     .description = "用户确认创建标签，校验确认令牌后入库",
     .action_type = "create_tag",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .ratio_only_allowed = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_tag,
     .param_count = 3,
     .params =
            {
                AI_TOOL_PARAM_REQ("name", "string", "标签名称"),
                AI_TOOL_PARAM("color", "string", "标签颜色"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
};

void
ai_tool_metadata_register_write(void)
{
    ai_tool_register_specs(s_metadata_write_specs,
                           sizeof(s_metadata_write_specs) / sizeof(s_metadata_write_specs[0]));
}
