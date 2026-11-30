#include "services/ai/tools/budget_tool.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/cashflow/usecases.h"
#include "application/dca/usecases.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "common/db.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "services/ai/tools/budget_tool_internal.h"

static char*
exec_get_savings_goals(const ai_tool_t*         tool,
                       const ai_tool_context_t* ctx,
                       const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    bool include_completed = true;
    if (args && csilk_json_get(args, "include_completed")) {
        include_completed = csilk_json_get_bool(args, "include_completed");
    }

    csilk_json_t* rows = mf_ai_repo_savings_goals_list(ctx->pool, ctx->user_id);
    csilk_json_t* goals = csilk_json_array();

    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    tm_now.tm_hour = 0;
    tm_now.tm_min = 0;
    tm_now.tm_sec = 0;
    time_t tnow = mktime(&tm_now);

    double total_target = 0.0, total_current = 0.0;
    int    overdue_count = 0, completed_count = 0;

    if (rows && csilk_json_is_array(rows)) {
        size_t n = csilk_json_array_size(rows);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* r = csilk_json_array_get(rows, i);
            double              tgt = db_get_num(r, "target_amount");
            double              cur = db_get_num(r, "current_amount");
            if (tgt < 0.0) {
                tgt = 0.0;
            }
            if (cur < 0.0) {
                cur = 0.0;
            }
            double prog = (tgt > 0.0) ? (cur / tgt) * 100.0 : 0.0;
            if (prog > 100.0) {
                prog = 100.0;
            }
            bool is_completed = (tgt > 0.0 && cur >= tgt);
            if (is_completed) {
                completed_count++;
            }
            if (!include_completed && is_completed) {
                continue;
            }

            const char* deadline = csilk_json_get_string(r, "deadline");
            if (!deadline) {
                deadline = "";
            }
            bool is_overdue = false;
            int  days_left = -1;
            if (deadline[0] && !is_completed) {
                int y = 0, m = 0, d = 0;
                if (sscanf(deadline, "%d-%d-%d", &y, &m, &d) == 3) {
                    struct tm dl = {0};
                    dl.tm_year = y - 1900;
                    dl.tm_mon = m - 1;
                    dl.tm_mday = d;
                    time_t tdl = mktime(&dl);
                    double diff = difftime(tdl, tnow) / 86400.0;
                    days_left = (int)diff;
                    if (diff < 0.0) {
                        is_overdue = true;
                        overdue_count++;
                    }
                }
            }

            total_target += tgt;
            total_current += cur;

            csilk_json_t* o = csilk_json_object();
            csilk_json_add_number(o, "id", (double)db_get_int(r, "id"));
            csilk_json_add_string(
                o,
                "name",
                csilk_json_get_string(r, "name") ? csilk_json_get_string(r, "name") : "");
            csilk_json_add_number(o, "target_amount", tgt);
            csilk_json_add_number(o, "current_amount", cur);
            csilk_json_add_number(o, "remaining_amount", tgt > cur ? tgt - cur : 0.0);
            csilk_json_add_number(o, "progress_pct", prog);
            csilk_json_add_string(o, "deadline", deadline);
            csilk_json_add_number(o, "days_left", (double)days_left);
            csilk_json_add_bool(o, "is_overdue", is_overdue);
            csilk_json_add_bool(o, "is_completed", is_completed);
            csilk_json_add_string(
                o,
                "note",
                csilk_json_get_string(r, "note") ? csilk_json_get_string(r, "note") : "");
            csilk_json_array_append(goals, o);
        }
        csilk_json_free(rows);
    }

    double overall_pct = (total_target > 0.0) ? (total_current / total_target) * 100.0 : 0.0;

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "total", (double)csilk_json_array_size(goals));
    csilk_json_add_number(res, "total_target_amount", total_target);
    csilk_json_add_number(res, "total_current_amount", total_current);
    csilk_json_add_number(res, "overall_progress_pct", overall_pct);
    csilk_json_add_number(res, "overdue_count", (double)overdue_count);
    csilk_json_add_number(res, "completed_count", (double)completed_count);
    csilk_json_add_array(res, "goals", goals);
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_savings_goal(const ai_tool_t*         tool,
                          const ai_tool_context_t* ctx,
                          const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* name = args ? csilk_json_get_string(args, "name") : NULL;
    double      target_amount = args ? db_get_num(args, "target_amount") : 0.0;
    double      current_amount = args ? db_get_num(args, "current_amount") : 0.0;
    const char* deadline = args ? csilk_json_get_string(args, "deadline") : NULL;
    const char* note = args ? csilk_json_get_string(args, "note") : NULL;
    int64_t     goal_id = args ? db_get_int(args, "goal_id") : 0;

    if (!name || !name[0]) {
        return ai_tool_json_error("目标名称不能为空", 1002);
    }
    if (target_amount <= 0.0) {
        return ai_tool_json_error("target_amount must be positive", 1002);
    }
    if (current_amount < 0.0) {
        return ai_tool_json_error("current_amount cannot be negative", 1002);
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "goal_id", (double)(goal_id > 0 ? goal_id : 0));
    csilk_json_add_string(proposed_args, "name", name);
    csilk_json_add_number(proposed_args, "target_amount", target_amount);
    csilk_json_add_number(proposed_args, "current_amount", current_amount);
    csilk_json_add_string(proposed_args, "deadline", deadline ? deadline : "");
    csilk_json_add_string(proposed_args, "note", note ? note : "");

    char* out = ai_tool_propose_finalize(
        ctx, "savings_goal", "confirm_proposed_savings_goal", AI_RISK_MEDIUM, proposed_args, NULL);
    csilk_json_free(proposed_args);
    return out;
}

static char*
exec_confirm_proposed_savings_goal(const ai_tool_t*         tool,
                                   const ai_tool_context_t* ctx,
                                   const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_savings_goal", args);
    if (verr) {
        return verr;
    }

    int64_t     goal_id = args ? db_get_int(args, "goal_id") : 0;
    const char* name = args ? csilk_json_get_string(args, "name") : NULL;
    double      target_amount = args ? db_get_num(args, "target_amount") : 0.0;
    double      current_amount = args ? db_get_num(args, "current_amount") : 0.0;
    const char* deadline = args ? csilk_json_get_string(args, "deadline") : "";
    const char* note = args ? csilk_json_get_string(args, "note") : "";

    int64_t saved_id = 0;
    if (mf_ai_repo_savings_goal_upsert(ctx->pool,
                                       ctx->user_id,
                                       goal_id,
                                       name,
                                       target_amount,
                                       current_amount,
                                       deadline,
                                       note,
                                       &saved_id) != 0 ||
        saved_id <= 0) {
        return ai_tool_json_error(goal_id > 0 ? "目标不存在或更新失败" : "创建储蓄目标失败", 1003);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)saved_id);
    csilk_json_add_string(res, "name", name ? name : "");
    csilk_json_add_string(res, "message", goal_id > 0 ? "储蓄目标已更新" : "储蓄目标创建成功");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_delete_savings_goal(const ai_tool_t*         tool,
                                 const ai_tool_context_t* ctx,
                                 const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t goal_id = args ? db_get_int(args, "goal_id") : 0;
    if (goal_id <= 0 && args) {
        goal_id = db_get_int(args, "id");
    }
    if (goal_id <= 0) {
        return ai_tool_json_error("missing goal_id", 1002);
    }

    csilk_json_t* cur = mf_ai_repo_savings_goal_get(ctx->pool, ctx->user_id, goal_id);
    if (!cur) {
        return ai_tool_json_error("储蓄目标不存在或无权限", 1003);
    }
    const char* name = csilk_json_get_string(cur, "name") ? csilk_json_get_string(cur, "name") : "";
    double      tgt = db_get_num(cur, "target_amount");
    double      cur_amt = db_get_num(cur, "current_amount");

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "goal_id", (double)goal_id);

    char amt_buf[96], summary[160];
    snprintf(amt_buf, sizeof(amt_buf), "¥%.2f / ¥%.2f", cur_amt, tgt);
    snprintf(summary, sizeof(summary), "删除储蓄目标 #%lld · %s", (long long)goal_id, name);

    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "目标名称", name, false);
    ai_tool_detail_add(details, "已攒 / 目标", amt_buf, true);

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "delete");
    csilk_json_add_string(extra, "risk_level", "high");
    csilk_json_add_string(extra, "danger_warning", "删除后该储蓄目标将被永久移除，不可撤销");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "target_details", details);

    csilk_json_free(cur);

    char* out = ai_tool_propose_finalize(ctx,
                                         "delete_savings_goal",
                                         "confirm_proposed_delete_savings_goal",
                                         AI_RISK_HIGH,
                                         proposed_args,
                                         extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_delete_savings_goal(const ai_tool_t*         tool,
                                          const ai_tool_context_t* ctx,
                                          const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_delete_savings_goal", args);
    if (verr) {
        return verr;
    }

    int64_t goal_id = db_get_int(args, "goal_id");
    if (mf_ai_repo_savings_goal_delete(ctx->pool, ctx->user_id, goal_id) != 0) {
        return ai_tool_json_error("储蓄目标不存在或删除失败", 1003);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)goal_id);
    csilk_json_add_string(res, "message", "储蓄目标已删除");
    return ai_tool_json_serialize_free(res);
}

static const ai_tool_spec_t s_savings_goal_tool_specs[] = {
    {
     .name = "get_savings_goals",
     .description = "查询当前用户的储蓄与理财目标列表、完成进度、剩余金额与到期状态",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_get_savings_goals,
     .param_count = 1,
     .params =
            {
                AI_TOOL_PARAM("include_completed", "boolean", "是否包含已完成目标，默认 true"),
            }, },
    {
     .name = "propose_savings_goal",
     .description = "拟创建或更新储蓄/预算目标，生成防篡改确认草案；成功后须输出 ```action 卡片"
                       "（action_type: savings_goal）由用户确认后入库", .permission = AI_PERM_WRITE,
     .risk = AI_RISK_MEDIUM,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_savings_goal,
     .param_count = 6,
     .params =
            {
                AI_TOOL_PARAM_REQ("name", "string", "目标名称（如 应急备用金、年度旅行基金）"),
                AI_TOOL_PARAM_REQ("target_amount", "number", "目标金额（必须大于 0）"),
                AI_TOOL_PARAM("current_amount", "number", "当前已攒金额，默认 0"),
                AI_TOOL_PARAM("deadline", "string", "可选截止日期 YYYY-MM-DD"),
                AI_TOOL_PARAM("note", "string", "可选备注说明"),
                AI_TOOL_PARAM(
                    "goal_id", "integer", "可选目标 ID（>0 为更新已有目标，不填或 0 为新建）"),
            }, },
    {
     .name = "confirm_proposed_savings_goal",
     .description = "用户确认保存储蓄/预算目标，校验确认令牌后入库",
     .action_type = "savings_goal",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_savings_goal,
     .param_count = 7,
     .params =
            {
                AI_TOOL_PARAM("goal_id", "integer", "目标 ID"),
                AI_TOOL_PARAM_REQ("name", "string", "目标名称"),
                AI_TOOL_PARAM_REQ("target_amount", "number", "目标金额"),
                AI_TOOL_PARAM("current_amount", "number", "当前已攒金额"),
                AI_TOOL_PARAM("deadline", "string", "截止日期 YYYY-MM-DD"),
                AI_TOOL_PARAM("note", "string", "备注"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
    {
     .name = "propose_delete_savings_goal",
     .description = "拟删除指定储蓄目标，生成高危确认卡片（action_type: delete_savings_goal）",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_delete_savings_goal,
     .param_count = 1,
     .params =
            {
                AI_TOOL_PARAM_REQ("goal_id", "integer", "待删除储蓄目标 ID"),
            }, },
    {
     .name = "confirm_proposed_delete_savings_goal",
     .description = "用户确认删除储蓄目标",
     .action_type = "delete_savings_goal",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_delete_savings_goal,
     .param_count = 2,
     .params =
            {
                AI_TOOL_PARAM_REQ("goal_id", "integer", "目标 ID"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
};

void
mf_ai_savings_goal_tool_register_all(void)
{
    ai_tool_register_specs(s_savings_goal_tool_specs,
                           sizeof(s_savings_goal_tool_specs) /
                               sizeof(s_savings_goal_tool_specs[0]));
}
