#include "services/ai/tools/budget_tool.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/cashflow/usecases.h"
#include "application/dca/usecases.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "services/ai/tools/budget_tool_internal.h"

static char*
exec_get_cashflow_schedules(const ai_tool_t*         tool,
                            const ai_tool_context_t* ctx,
                            const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t page = 1, page_size = 20;
    ai_tool_parse_pagination(args, 20, 100, &page, &page_size);

    csilk_json_t*             list = NULL;
    int64_t                   total = 0;
    cashflow_usecase_result_t cres = {0};
    if (cashflow_usecase_list_schedules_paged(
            ctx->pool, ctx->user_id, ledger_id, page, page_size, &list, &total, &cres) != 0) {
        if (list) {
            csilk_json_free(list);
        }
        return ai_tool_json_error(cres.message[0] ? cres.message : "failed to query schedules",
                                  cres.code);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "ledger_id", (double)ledger_id);
    csilk_json_add_number(res, "total", (double)total);
    csilk_json_add_number(res, "page", (double)page);
    csilk_json_add_number(res, "page_size", (double)page_size);
    csilk_json_add_array(res, "schedules", list ? list : csilk_json_array());
    return ai_tool_json_serialize_free(res);
}

static bool
resolve_budget_category(const ai_tool_context_t* ctx,
                        int64_t                  cid_in,
                        const char*              cname_in,
                        int64_t*                 out_cid,
                        char*                    out_cname,
                        size_t                   out_sz)
{
    *out_cid = 0;
    snprintf(out_cname, out_sz, "月度总预算");
    if (cid_in == 0 && (!cname_in || !cname_in[0] || strcmp(cname_in, "月度总预算") == 0 ||
                        strcmp(cname_in, "总预算") == 0 || strcasecmp(cname_in, "total") == 0)) {
        return true;
    }

    csilk_json_t* cats = mf_ai_repo_category_list(ctx->pool, ctx->user_id, "expense");
    bool          matched = false;
    if (cats && csilk_json_is_array(cats)) {
        for (size_t i = 0; i < csilk_json_array_size(cats); i++) {
            const csilk_json_t* c = csilk_json_array_get(cats, i);
            int64_t             cid = db_get_int(c, "id");
            const char*         cn = csilk_json_get_string(c, "name");
            if ((cid_in > 0 && cid == cid_in) || (cid_in <= 0 && cname_in && cname_in[0] && cn &&
                                                  ai_tool_str_icontains(cn, cname_in))) {
                *out_cid = cid;
                snprintf(out_cname, out_sz, "%s", cn ? cn : "");
                matched = true;
                break;
            }
        }
        csilk_json_free(cats);
    }
    return matched;
}

static char*
exec_propose_set_budget(const ai_tool_t*         tool,
                        const ai_tool_context_t* ctx,
                        const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    double      limit = args ? db_get_num(args, "monthly_limit") : 0.0;
    int64_t     cid_in = args ? db_get_int(args, "category_id") : 0;
    const char* cname_in = args ? csilk_json_get_string(args, "category_name") : NULL;
    double      threshold = (args && csilk_json_get(args, "alert_threshold_pct"))
                                ? db_get_num(args, "alert_threshold_pct")
                                : 80.0;
    const char* note = args ? csilk_json_get_string(args, "note") : "";

    if (!isfinite(limit) || limit <= 0.0) {
        return ai_tool_json_error("monthly_limit 必须大于 0", 1002);
    }
    if (!isfinite(threshold) || threshold <= 0.0 || threshold > 200.0) {
        threshold = 80.0;
    }

    int64_t ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);
    if (!budget_has_editor_role(ctx->pool, ledger_id, ctx->user_id)) {
        return ai_tool_json_error("Forbidden: 需要账本 owner/editor 权限才能设置预算", 1004);
    }
    int64_t cid = 0;
    char    cname[128] = {0};
    if (!resolve_budget_category(ctx, cid_in, cname_in, &cid, cname, sizeof(cname))) {
        return ai_tool_json_error("未匹配到支出分类", 1003);
    }

    csilk_json_t* existing = mf_budget_repo_get(ctx->pool, ctx->user_id, ledger_id, cid);

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "ledger_id", (double)ledger_id);
    csilk_json_add_number(proposed_args, "category_id", (double)cid);
    csilk_json_add_number(proposed_args, "monthly_limit", limit);
    csilk_json_add_number(proposed_args, "alert_threshold_pct", threshold);
    csilk_json_add_string(proposed_args, "note", note ? note : "");

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "category_name", cname);
    if (existing) {
        double      old_lim = db_get_num(existing, "monthly_limit");
        double      old_thr = db_get_num(existing, "alert_threshold_pct");
        const char* old_note =
            csilk_json_get_string(existing, "note") ? csilk_json_get_string(existing, "note") : "";
        csilk_json_t* diff = csilk_json_array();
        ai_tool_diff_add_num(diff, "monthly_limit", "月度预算上限", old_lim, limit, "¥", 2, true);
        ai_tool_diff_add_num(
            diff, "alert_threshold_pct", "预警阈值(%)", old_thr, threshold, "", 0, false);
        ai_tool_diff_add(diff, "note", "备注", old_note, note ? note : "", false);

        csilk_json_add_string(extra, "operation", "update");
        csilk_json_add_string(extra, "target_summary", cname);
        csilk_json_add_array(extra, "diff", diff);
        csilk_json_free(existing);
    } else {
        char lim_buf[64], thr_buf[32];
        snprintf(lim_buf, sizeof(lim_buf), "¥%.2f", limit);
        snprintf(thr_buf, sizeof(thr_buf), "%.0f%%", threshold);
        csilk_json_t* details = csilk_json_array();
        ai_tool_detail_add(details, "预算范围", cname, false);
        ai_tool_detail_add(details, "月度上限", lim_buf, true);
        ai_tool_detail_add(details, "预警阈值", thr_buf, false);

        csilk_json_add_string(extra, "operation", "create");
        csilk_json_add_string(extra, "target_summary", cname);
        csilk_json_add_array(extra, "target_details", details);
    }

    char* out = ai_tool_propose_finalize(
        ctx, "set_budget", "confirm_proposed_set_budget", AI_RISK_MEDIUM, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_set_budget(const ai_tool_t*         tool,
                                 const ai_tool_context_t* ctx,
                                 const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_set_budget", args);
    if (verr) {
        return verr;
    }

    int64_t     ledger_id = db_get_int(args, "ledger_id");
    int64_t     cid = db_get_int(args, "category_id");
    char        limit_s[64] = {0};
    char        thr_s[64] = {0};
    (void)db_get_decimal_str(args, "monthly_limit", limit_s, sizeof(limit_s));
    (void)db_get_decimal_str(args, "alert_threshold_pct", thr_s, sizeof(thr_s));
    const char* note = csilk_json_get_string(args, "note");
    if (ledger_id <= 0) {
        ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);
    }
    if (!budget_has_editor_role(ctx->pool, ledger_id, ctx->user_id)) {
        return ai_tool_json_error("Forbidden: 需要账本 owner/editor 权限才能设置预算", 1004);
    }

    int64_t out_id = 0;
    if (mf_budget_repo_upsert_str(
            ctx->pool, ctx->user_id, ledger_id, cid, limit_s, thr_s, note, &out_id) != 0 ||
        out_id <= 0) {
        return ai_tool_json_error("保存预算失败", 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)out_id);
    csilk_json_add_string(res, "message", "月度预算上限已保存，预算预警将立即生效");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_delete_budget(const ai_tool_t*         tool,
                           const ai_tool_context_t* ctx,
                           const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t       budget_id = args ? db_get_int(args, "budget_id") : 0;
    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);
    csilk_json_t* cur = NULL;
    if (budget_id > 0) {
        cur = mf_budget_repo_get_by_id(ctx->pool, ctx->user_id, budget_id);
    } else {
        int64_t     cid = 0;
        char        cname[128] = {0};
        int64_t     cid_in = args ? db_get_int(args, "category_id") : 0;
        const char* cname_in = args ? csilk_json_get_string(args, "category_name") : NULL;
        if (!resolve_budget_category(ctx, cid_in, cname_in, &cid, cname, sizeof(cname))) {
            return ai_tool_json_error("未匹配到支出分类", 1003);
        }
        cur = mf_budget_repo_get(ctx->pool, ctx->user_id, ledger_id, cid);
    }
    if (!cur) {
        return ai_tool_json_error("预算配置不存在", 1003);
    }

    int64_t bid = db_get_int(cur, "id");
    int64_t cur_lid = db_get_int(cur, "ledger_id");
    if (cur_lid <= 0) {
        cur_lid = ledger_id;
    }
    int64_t active_lid = ai_tool_resolve_ledger_id(ctx, args, false);
    if (active_lid > 0 && cur_lid > 0 && cur_lid != active_lid) {
        csilk_json_free(cur);
        return ai_tool_json_error("Forbidden: 目标预算不属于当前活动账本", 1004);
    }
    if (!budget_has_editor_role(ctx->pool, cur_lid, ctx->user_id)) {
        csilk_json_free(cur);
        return ai_tool_json_error("Forbidden: 需要账本 owner/editor 权限才能删除预算", 1004);
    }
    const char* cname = csilk_json_get_string(cur, "category_name")
                            ? csilk_json_get_string(cur, "category_name")
                            : "月度预算";
    double      limit = db_get_num(cur, "monthly_limit");

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)bid);

    char lim_buf[64], summary[160];
    snprintf(lim_buf, sizeof(lim_buf), "¥%.2f", limit);
    snprintf(summary, sizeof(summary), "删除预算 #%lld · %s", (long long)bid, cname);

    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "预算范围", cname, false);
    ai_tool_detail_add(details, "原月度上限", lim_buf, true);

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "delete");
    csilk_json_add_string(extra, "risk_level", "high");
    csilk_json_add_string(
        extra, "danger_warning", "删除后该分类/账本将退回历史均值基线，不再按固定上限预警");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "target_details", details);

    csilk_json_free(cur);

    char* out = ai_tool_propose_finalize(
        ctx, "delete_budget", "confirm_proposed_delete_budget", AI_RISK_HIGH, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_delete_budget(const ai_tool_t*         tool,
                                    const ai_tool_context_t* ctx,
                                    const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_delete_budget", args);
    if (verr) {
        return verr;
    }

    int64_t       id = db_get_int(args, "id");
    csilk_json_t* cur = mf_budget_repo_get_by_id(ctx->pool, ctx->user_id, id);
    if (cur) {
        int64_t cur_lid = db_get_int(cur, "ledger_id");
        csilk_json_free(cur);
        int64_t active_lid = ai_tool_resolve_ledger_id(ctx, args, false);
        if (active_lid > 0 && cur_lid > 0 && cur_lid != active_lid) {
            return ai_tool_json_error("Forbidden: 目标预算不属于当前活动账本", 1004);
        }
        if (cur_lid > 0 && !budget_has_editor_role(ctx->pool, cur_lid, ctx->user_id)) {
            return ai_tool_json_error("Forbidden: 需要账本 owner/editor 权限才能删除预算", 1004);
        }
    }
    if (mf_budget_repo_delete_by_id(ctx->pool, ctx->user_id, id) != 0) {
        return ai_tool_json_error("预算条目不存在或无权限", 1003);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)id);
    csilk_json_add_string(res, "message", "预算配置已删除");
    return ai_tool_json_serialize_free(res);
}

static const ai_tool_spec_t s_budget_tool_specs[] = {
    {
     .name = "get_budget_status",
     .description = "读取指定月份的分类预算执行进度、历史消费均值基准、月末外推与超支风险预警",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_get_budget_status,
     .param_count = 3,
     .params =
            {
                AI_TOOL_PARAM("month", "string", "月份 YYYY-MM，默认当月"),
                AI_TOOL_PARAM(
                    "multiplier", "number", "基于历史月均消费的预算系数，默认 1.2（范围 0.5-3.0）"),
                AI_TOOL_PARAM(
                    "monthly_budget_limit", "number", "可选月度总预算上限金额（覆盖自动基准）"),
            }, },
    {
     .name = "get_dca_plans",
     .description = "查询用户的基金/股票定投计划列表、投入进度、收益率与止盈达标情况",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_get_dca_plans,
     .param_count = 4,
     .params =
            {
                AI_TOOL_PARAM_ENUM("status",
                                   "计划状态筛选：active, paused, completed",
                                   false,
                                   "active",
                                   "paused",
                                   "completed"),
                AI_TOOL_PARAM("ledger_id", "integer", "可选账本 ID"),
                AI_TOOL_PARAM("page", "integer", "当前页码，默认 1"),
                AI_TOOL_PARAM("page_size", "integer", "每页条数，默认 20"),
            }, },
    {
     .name = "get_cashflow_schedules",
     .description = "查询用户的周期性被动现金流计划（股息、利息、房租、到期兑付等）",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_get_cashflow_schedules,
     .param_count = 3,
     .params =
            {
                AI_TOOL_PARAM("ledger_id", "integer", "可选账本 ID"),
                AI_TOOL_PARAM("page", "integer", "当前页码，默认 1"),
                AI_TOOL_PARAM("page_size", "integer", "每页条数，默认 20"),
            }, },
    {
     .name = "propose_set_budget",
     .description = "拟设置或调整月度总预算或指定支出分类的月度预算上限，生成确认草案（action_"
                       "type: set_budget）", .permission = AI_PERM_WRITE,
     .risk = AI_RISK_MEDIUM,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_set_budget,
     .param_count = 5,
     .params =
            {
                AI_TOOL_PARAM_REQ("monthly_limit", "number", "月度预算上限金额（必须大于 0）"),
                AI_TOOL_PARAM("category_id", "integer", "支出分类 ID（0 或不填表示月度总预算）"),
                AI_TOOL_PARAM("category_name",
                              "string",
                              "支出分类名称（如 餐饮、交通；不填或填'月度总预算'表示总预算）"),
                AI_TOOL_PARAM("alert_threshold_pct", "number", "预警阈值百分比（默认 80）"),
                AI_TOOL_PARAM("note", "string", "可选备注"),
            }, },
    {
     .name = "confirm_proposed_set_budget",
     .description = "用户确认保存月度预算上限",
     .action_type = "set_budget",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_set_budget,
     .param_count = 6,
     .params =
            {
                AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
                AI_TOOL_PARAM("category_id", "integer", "分类 ID"),
                AI_TOOL_PARAM_REQ("monthly_limit", "number", "月度上限"),
                AI_TOOL_PARAM("alert_threshold_pct", "number", "预警阈值"),
                AI_TOOL_PARAM("note", "string", "备注"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
    {
     .name = "propose_delete_budget",
     .description =
            "拟删除指定的月度预算上限配置，生成高危确认卡片（action_type: delete_budget）",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_delete_budget,
     .param_count = 3,
     .params =
            {
                AI_TOOL_PARAM("budget_id", "integer", "预算配置 ID"),
                AI_TOOL_PARAM("category_id", "integer", "支出分类 ID（0 表示总预算）"),
                AI_TOOL_PARAM("category_name", "string", "支出分类名称"),
            }, },
    {
     .name = "confirm_proposed_delete_budget",
     .description = "用户确认删除月度预算配置",
     .action_type = "delete_budget",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_delete_budget,
     .param_count = 2,
     .params =
            {
                AI_TOOL_PARAM_REQ("id", "integer", "预算 ID"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
};

void
ai_tool_budget_register_all(void)
{
    ai_tool_register_specs(s_budget_tool_specs,
                           sizeof(s_budget_tool_specs) / sizeof(s_budget_tool_specs[0]));
    mf_ai_savings_goal_tool_register_all();
}
