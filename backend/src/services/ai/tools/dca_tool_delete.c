#include "services/ai/tools/dca_tool_delete.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/dca/usecases.h"
#include "common/db.h"
#include <stdio.h>

static char*
exec_propose_delete_dca_plan(const ai_tool_t*         tool,
                             const ai_tool_context_t* ctx,
                             const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t plan_id = args ? db_get_int(args, "plan_id") : 0;
    if (plan_id <= 0 && args) {
        plan_id = db_get_int(args, "id");
    }
    if (plan_id <= 0) {
        return ai_tool_json_error("missing plan_id", 1002);
    }

    int64_t              ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    dca_usecase_result_t gres = {0};
    csilk_json_t*        arr = dca_usecase_get_plan(ctx->pool, ctx->user_id, ledger_id, plan_id, &gres);
    if (!arr || csilk_json_array_size(arr) == 0) {
        if (arr) {
            csilk_json_free(arr);
        }
        return ai_tool_json_error("定投计划不存在", 1003);
    }
    const csilk_json_t* cur = csilk_json_array_get(arr, 0);
    int64_t             cur_lid = db_get_int(cur, "ledger_id");
    const char*         cur_name = csilk_json_get_string(cur, "name") ? csilk_json_get_string(cur, "name") : "";
    const char*         cur_freq =
        csilk_json_get_string(cur, "frequency") ? csilk_json_get_string(cur, "frequency") : "";
    double cur_amt = db_get_num(cur, "amount");

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)plan_id);
    csilk_json_add_number(proposed_args, "ledger_id", (double)cur_lid);

    char amt_buf[64], summary[160];
    snprintf(amt_buf, sizeof(amt_buf), "¥%.2f / %s", cur_amt, cur_freq);
    snprintf(summary, sizeof(summary), "删除定投计划 #%lld · %s", (long long)plan_id, cur_name);

    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "计划名称", cur_name, false);
    ai_tool_detail_add(details, "每期金额", amt_buf, true);

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "delete");
    csilk_json_add_string(extra, "risk_level", "high");
    csilk_json_add_string(extra, "danger_warning", "删除后将停止该定投计划排期并清除待执行批次，不可撤销");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "target_details", details);

    csilk_json_free(arr);

    char* out = ai_tool_propose_finalize(
        ctx, "delete_dca_plan", "confirm_proposed_delete_dca_plan", AI_RISK_HIGH, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_delete_dca_plan(const ai_tool_t*         tool,
                                      const ai_tool_context_t* ctx,
                                      const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_delete_dca_plan", args);
    if (verr) {
        return verr;
    }

    int64_t              plan_id = db_get_int(args, "id");
    int64_t              ledger_id = db_get_int(args, "ledger_id");
    dca_usecase_result_t dres = {0};
    if (dca_usecase_delete_plan(ctx->pool, ctx->user_id, ledger_id, plan_id, &dres) != 0 ||
        dres.code != 0) {
        return ai_tool_json_error(dres.message[0] ? dres.message : "删除定投计划失败",
                                  dres.code ? dres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)plan_id);
    csilk_json_add_string(res, "message", "定投计划已删除");
    return ai_tool_json_serialize_free(res);
}

static const ai_tool_spec_t s_dca_delete_specs[] = {
    {
        .name = "propose_delete_dca_plan",
        .description = "拟删除指定定投计划，生成高危确认卡片（action_type: delete_dca_plan）",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .execute = exec_propose_delete_dca_plan,
        .param_count = 1,
        .params = {
            AI_TOOL_PARAM_REQ("plan_id", "integer", "待删除定投计划 ID"),
        },
    },
    {
        .name = "confirm_proposed_delete_dca_plan",
        .description = "用户确认删除定投计划",
        .action_type = "delete_dca_plan",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .internal_only = true,
        .execute = exec_confirm_proposed_delete_dca_plan,
        .param_count = 3,
        .params = {
            AI_TOOL_PARAM_REQ("id", "integer", "计划 ID"),
            AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
            AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
        },
    },
};

void
ai_tool_dca_register_delete(void)
{
    ai_tool_register_specs(s_dca_delete_specs,
                           sizeof(s_dca_delete_specs) / sizeof(s_dca_delete_specs[0]));
}
