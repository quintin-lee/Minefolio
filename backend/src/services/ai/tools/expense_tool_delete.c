#include "services/ai/tools/expense_tool_delete.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/daily_expense/usecases.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <string.h>

static char*
exec_propose_delete_daily_expense(const ai_tool_t*         tool,
                                  const ai_tool_context_t* ctx,
                                  const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t exp_id = args ? db_get_int(args, "expense_id") : 0;
    if (exp_id <= 0 && args) {
        exp_id = db_get_int(args, "id");
    }
    if (exp_id <= 0) {
        return ai_tool_json_error("missing expense_id", 1002);
    }

    csilk_json_t* cur = mf_ai_repo_daily_expense_get(ctx->pool, ctx->user_id, exp_id);
    if (!cur) {
        return ai_tool_json_error("日常收支记录不存在或无权限", 1003);
    }

    int64_t cur_lid = db_get_int(cur, "ledger_id");
    char*   gerr = ai_tool_guard_record_access(ctx, args, cur_lid, db_get_int(cur, "account_id"));
    if (gerr) {
        csilk_json_free(cur);
        return gerr;
    }
    const char* cur_type = csilk_json_get_string(cur, "expense_type")
                               ? csilk_json_get_string(cur, "expense_type")
                               : "expense";
    double      cur_amt = db_get_num(cur, "amount");
    const char* cur_cat = csilk_json_get_string(cur, "category_name")
                              ? csilk_json_get_string(cur, "category_name")
                              : "—";
    const char* cur_asset =
        csilk_json_get_string(cur, "asset_name") ? csilk_json_get_string(cur, "asset_name") : "—";
    const char* cur_date = csilk_json_get_string(cur, "expense_date")
                               ? csilk_json_get_string(cur, "expense_date")
                               : "—";
    const char* cur_note =
        csilk_json_get_string(cur, "note") ? csilk_json_get_string(cur, "note") : "";

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)exp_id);
    csilk_json_add_number(proposed_args, "ledger_id", (double)cur_lid);

    char amt_buf[64], summary[256];
    snprintf(amt_buf, sizeof(amt_buf), "¥%.2f", cur_amt);
    snprintf(
        summary, sizeof(summary), "删除流水 #%lld · %s %s", (long long)exp_id, cur_cat, amt_buf);

    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "类型", strcmp(cur_type, "income") == 0 ? "收入" : "支出", false);
    ai_tool_detail_add(details, "金额", amt_buf, true);
    ai_tool_detail_add(details, "分类", cur_cat, false);
    ai_tool_detail_add(details, "账户", cur_asset, false);
    ai_tool_detail_add(details, "日期", cur_date, false);
    if (cur_note[0]) {
        ai_tool_detail_add(details, "备注", cur_note, false);
    }

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "delete");
    csilk_json_add_string(extra, "risk_level", "high");
    csilk_json_add_string(extra, "danger_warning", "删除后将同步回滚关联账户余额，且不可撤销");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "target_details", details);

    csilk_json_free(cur);

    char* out = ai_tool_propose_finalize(ctx,
                                         "delete_daily_expense",
                                         "confirm_proposed_delete_expense",
                                         AI_RISK_HIGH,
                                         proposed_args,
                                         extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_delete_expense(const ai_tool_t*         tool,
                                     const ai_tool_context_t* ctx,
                                     const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_delete_expense", args);
    if (verr) {
        return verr;
    }

    int64_t       id = db_get_int(args, "id");
    csilk_json_t* cur = mf_ai_repo_daily_expense_get(ctx->pool, ctx->user_id, id);
    if (!cur) {
        return ai_tool_json_error("日常收支记录不存在或无权限", 1003);
    }
    int64_t cur_lid = db_get_int(cur, "ledger_id");
    int64_t cur_acc_id = db_get_int(cur, "account_id");
    csilk_json_free(cur);
    char* gerr = ai_tool_guard_record_access(ctx, args, cur_lid, cur_acc_id);
    if (gerr) {
        return gerr;
    }
    int64_t ledger_id = db_get_int(args, "ledger_id");
    daily_expense_usecase_result_t ures = {0};
    if (daily_expense_usecase_delete(ctx->pool, ctx->user_id, ledger_id, id, &ures) != 0 ||
        ures.code != 0) {
        return ai_tool_json_error(ures.message[0] ? ures.message : "删除收支失败",
                                  ures.code ? ures.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)id);
    csilk_json_add_string(res, "message", "日常收支已删除，关联账户余额已回滚");
    return ai_tool_json_serialize_free(res);
}

static const ai_tool_spec_t s_expense_delete_specs[] = {
    {
     .name = "propose_delete_daily_expense",
     .description =
            "拟删除指定日常收支流水，生成高危确认卡片（action_type: delete_daily_expense）",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_delete_daily_expense,
     .param_count = 1,
     .params =
            {
                AI_TOOL_PARAM_REQ("expense_id", "integer", "待删除日常收支记录 ID"),
            }, },
    {
     .name = "confirm_proposed_delete_expense",
     .description = "用户确认删除日常收支并回滚余额",
     .action_type = "delete_daily_expense",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_delete_expense,
     .param_count = 3,
     .params =
            {
                AI_TOOL_PARAM_REQ("id", "integer", "收支 ID"),
                AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
};

void
ai_tool_expense_register_delete(void)
{
    ai_tool_register_specs(s_expense_delete_specs,
                           sizeof(s_expense_delete_specs) / sizeof(s_expense_delete_specs[0]));
}
