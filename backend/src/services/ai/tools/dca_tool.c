#include "services/ai/tools/dca_tool.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/dca/usecases.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "common/db.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static bool
match_asset(const csilk_json_t* assets,
            int64_t             provided_id,
            const char*         provided_name,
            int64_t*            out_id,
            char*               out_name,
            size_t              out_sz)
{
    if (out_id) {
        *out_id = 0;
    }
    if (out_name && out_sz > 0) {
        out_name[0] = '\0';
    }
    if (!assets || !csilk_json_is_array(assets)) {
        return false;
    }
    size_t n = csilk_json_array_size(assets);
    if (provided_id > 0) {
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* it = csilk_json_array_get(assets, i);
            int64_t             id = db_get_int(it, "id");
            if (id == provided_id) {
                if (out_id) *out_id = id;
                const char* nm = csilk_json_get_string(it, "name");
                if (out_name && out_sz > 0) snprintf(out_name, out_sz, "%s", nm ? nm : "");
                return true;
            }
        }
    }
    if (provided_name && provided_name[0]) {
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* it = csilk_json_array_get(assets, i);
            const char*         nm = csilk_json_get_string(it, "name");
            if (nm && ai_tool_str_icontains(nm, provided_name)) {
                if (out_id) *out_id = db_get_int(it, "id");
                if (out_name && out_sz > 0) snprintf(out_name, out_sz, "%s", nm);
                return true;
            }
        }
    }
    return false;
}

static bool
is_valid_frequency(const char* f)
{
    return f && (strcmp(f, "daily") == 0 || strcmp(f, "weekly") == 0 ||
                 strcmp(f, "biweekly") == 0 || strcmp(f, "monthly") == 0);
}

static char*
exec_propose_create_dca_plan(const ai_tool_t*         tool,
                             const ai_tool_context_t* ctx,
                             const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* name = args ? csilk_json_get_string(args, "name") : NULL;
    double      amount = args ? db_get_num(args, "amount") : 0.0;
    const char* freq = args ? csilk_json_get_string(args, "frequency") : NULL;
    if (!freq || !freq[0]) {
        freq = "monthly";
    }
    int day_of_period =
        (args && csilk_json_get(args, "day_of_period")) ? (int)db_get_int(args, "day_of_period") : 1;
    int64_t     target_id_in = args ? db_get_int(args, "target_asset_id") : 0;
    const char* target_name_in = args ? csilk_json_get_string(args, "target_asset_name") : NULL;
    int64_t     fund_id_in = args ? db_get_int(args, "funding_asset_id") : 0;
    const char* fund_name_in = args ? csilk_json_get_string(args, "funding_asset_name") : NULL;
    double      tpr = args ? db_get_num(args, "target_profit_rate") : 0.0;
    double      tta = args ? db_get_num(args, "target_total_amount") : 0.0;
    int         ttp = args ? (int)db_get_int(args, "target_total_periods") : 0;
    const char* note = args ? csilk_json_get_string(args, "note") : "";

    if (!name || !name[0]) {
        return ai_tool_json_error("定投计划名称不能为空", 1002);
    }
    if (!isfinite(amount) || amount <= 0.0) {
        return ai_tool_json_error("定投金额必须大于 0", 1002);
    }
    if (!is_valid_frequency(freq)) {
        return ai_tool_json_error("frequency 必须为 daily / weekly / biweekly / monthly", 1002);
    }

    int64_t       ledger_id_hint = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t       total_assets = 0;
    csilk_json_t* assets = mf_ai_repo_asset_list_ledger(
        ctx->pool, ctx->user_id, ledger_id_hint, 1, 200, NULL, &total_assets);

    int64_t target_id = 0, funding_id = 0;
    char    target_name[128] = {0}, funding_name[128] = {0};
    if (!match_asset(assets, target_id_in, target_name_in, &target_id, target_name, sizeof(target_name))) {
        if (assets) csilk_json_free(assets);
        return ai_tool_json_error("未匹配到定投目标资产，请先通过 get_assets 确认", 1003);
    }
    if (!match_asset(assets, fund_id_in, fund_name_in, &funding_id, funding_name, sizeof(funding_name))) {
        if (assets) csilk_json_free(assets);
        return ai_tool_json_error("未匹配到定投扣款资金账户，请指定 funding_asset_id 或 funding_asset_name",
                                  1003);
    }
    if (assets) {
        csilk_json_free(assets);
    }
    if (target_id == funding_id) {
        return ai_tool_json_error("目标资产与扣款账户不能相同", 1002);
    }

    int64_t t_lid = 0, f_lid = 0;
    asset_get_ledger_and_account(ctx->pool, target_id, &t_lid, NULL);
    asset_get_ledger_and_account(ctx->pool, funding_id, &f_lid, NULL);
    if (t_lid > 0 && f_lid > 0 && t_lid != f_lid) {
        return ai_tool_json_error("目标资产与扣款账户必须属于同一账本", 1004);
    }
    int64_t ledger_id = t_lid > 0 ? t_lid : ai_tool_resolve_ledger_id(ctx, args, true);

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "ledger_id", (double)ledger_id);
    csilk_json_add_number(proposed_args, "target_asset_id", (double)target_id);
    csilk_json_add_number(proposed_args, "funding_asset_id", (double)funding_id);
    csilk_json_add_string(proposed_args, "name", name);
    csilk_json_add_string(proposed_args, "frequency", freq);
    csilk_json_add_number(proposed_args, "day_of_period", (double)day_of_period);
    csilk_json_add_number(proposed_args, "amount", amount);
    csilk_json_add_number(proposed_args, "target_profit_rate", tpr > 0.0 ? tpr : 0.0);
    csilk_json_add_number(proposed_args, "target_total_amount", tta > 0.0 ? tta : 0.0);
    csilk_json_add_number(proposed_args, "target_total_periods", (double)(ttp > 0 ? ttp : 0));
    csilk_json_add_string(proposed_args, "note", note ? note : "");

    char          amt_buf[64], day_buf[32];
    snprintf(amt_buf, sizeof(amt_buf), "¥%.2f / %s", amount, freq);
    snprintf(day_buf, sizeof(day_buf), "%d", day_of_period);
    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "计划名称", name, false);
    ai_tool_detail_add(details, "每期金额", amt_buf, true);
    ai_tool_detail_add(details, "目标标的", target_name, false);
    ai_tool_detail_add(details, "扣款账户", funding_name, false);
    ai_tool_detail_add(details, "扣款日", day_buf, false);

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "create");
    csilk_json_add_string(extra, "target_summary", name);
    csilk_json_add_string(extra, "target_asset_name", target_name);
    csilk_json_add_string(extra, "funding_asset_name", funding_name);
    csilk_json_add_array(extra, "target_details", details);

    ai_risk_level_t risk = (amount >= 50000.0) ? AI_RISK_HIGH : AI_RISK_MEDIUM;
    char*           out = ai_tool_propose_finalize(
        ctx, "create_dca_plan", "confirm_proposed_create_dca_plan", risk, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_create_dca_plan(const ai_tool_t*         tool,
                                      const ai_tool_context_t* ctx,
                                      const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_create_dca_plan", args);
    if (verr) {
        return verr;
    }

    char        amt_buf[64] = {0}, tta_buf[64] = {0};
    const char* amt_str = args ? db_get_decimal_str(args, "amount", amt_buf, sizeof(amt_buf)) : NULL;
    const char* tta_str =
        args ? db_get_decimal_str(args, "target_total_amount", tta_buf, sizeof(tta_buf)) : NULL;

    create_dca_plan_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = db_get_int(args, "ledger_id"),
        .target_asset_id = db_get_int(args, "target_asset_id"),
        .funding_asset_id = db_get_int(args, "funding_asset_id"),
        .name = csilk_json_get_string(args, "name"),
        .frequency = csilk_json_get_string(args, "frequency"),
        .day_of_period = (int)db_get_int(args, "day_of_period"),
        .amount = db_get_num(args, "amount"),
        .amount_str = amt_str,
        .target_profit_rate = db_get_num(args, "target_profit_rate"),
        .target_total_amount = db_get_num(args, "target_total_amount"),
        .target_total_amount_str = tta_str,
        .target_total_periods = (int)db_get_int(args, "target_total_periods"),
        .note = csilk_json_get_string(args, "note"),
    };
    if (cmd.ledger_id <= 0) {
        cmd.ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);
    }

    dca_usecase_result_t dres = {0};
    int64_t              new_id = dca_usecase_create_plan(ctx->pool, &cmd, &dres);
    if (new_id <= 0 || dres.code != 0) {
        return ai_tool_json_error(dres.message[0] ? dres.message : "创建定投计划失败",
                                  dres.code ? dres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)new_id);
    csilk_json_add_string(res, "message", "定投计划已创建");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_update_dca_plan(const ai_tool_t*         tool,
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
        if (arr) csilk_json_free(arr);
        return ai_tool_json_error("定投计划不存在", 1003);
    }
    const csilk_json_t* cur = csilk_json_array_get(arr, 0);

    int64_t     cur_lid = db_get_int(cur, "ledger_id");
    int64_t     cur_target = db_get_int(cur, "target_asset_id");
    int64_t     cur_fund = db_get_int(cur, "funding_asset_id");
    const char* cur_name = csilk_json_get_string(cur, "name") ? csilk_json_get_string(cur, "name") : "";
    const char* cur_freq =
        csilk_json_get_string(cur, "frequency") ? csilk_json_get_string(cur, "frequency") : "monthly";
    int         cur_day = (int)db_get_int(cur, "day_of_period");
    double      cur_amt = db_get_num(cur, "amount");
    double      cur_tpr = db_get_num(cur, "target_profit_rate");
    double      cur_tta = db_get_num(cur, "target_total_amount");
    int         cur_ttp = (int)db_get_int(cur, "target_total_periods");
    const char* cur_note = csilk_json_get_string(cur, "note") ? csilk_json_get_string(cur, "note") : "";

    const char* in_name = args ? csilk_json_get_string(args, "name") : NULL;
    const char* in_freq = args ? csilk_json_get_string(args, "frequency") : NULL;
    const char* in_note = args ? csilk_json_get_string(args, "note") : NULL;

    const char* new_name = (in_name && in_name[0]) ? in_name : cur_name;
    const char* new_freq = (in_freq && in_freq[0]) ? in_freq : cur_freq;
    if (!is_valid_frequency(new_freq)) {
        csilk_json_free(arr);
        return ai_tool_json_error("frequency 必须为 daily / weekly / biweekly / monthly", 1002);
    }
    int    new_day = (args && csilk_json_get(args, "day_of_period"))
                         ? (int)db_get_int(args, "day_of_period")
                         : cur_day;
    double new_amt = (args && csilk_json_get(args, "amount") && db_get_num(args, "amount") > 0.0)
                         ? db_get_num(args, "amount")
                         : cur_amt;
    double new_tpr = (args && csilk_json_get(args, "target_profit_rate"))
                         ? db_get_num(args, "target_profit_rate")
                         : cur_tpr;
    double new_tta = (args && csilk_json_get(args, "target_total_amount"))
                         ? db_get_num(args, "target_total_amount")
                         : cur_tta;
    int    new_ttp = (args && csilk_json_get(args, "target_total_periods"))
                         ? (int)db_get_int(args, "target_total_periods")
                         : cur_ttp;
    const char* new_note = (args && csilk_json_get(args, "note")) ? (in_note ? in_note : "") : cur_note;

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)plan_id);
    csilk_json_add_number(proposed_args, "ledger_id", (double)cur_lid);
    csilk_json_add_number(proposed_args, "target_asset_id", (double)cur_target);
    csilk_json_add_number(proposed_args, "funding_asset_id", (double)cur_fund);
    csilk_json_add_string(proposed_args, "name", new_name);
    csilk_json_add_string(proposed_args, "frequency", new_freq);
    csilk_json_add_number(proposed_args, "day_of_period", (double)new_day);
    csilk_json_add_number(proposed_args, "amount", new_amt);
    csilk_json_add_number(proposed_args, "target_profit_rate", new_tpr);
    csilk_json_add_number(proposed_args, "target_total_amount", new_tta);
    csilk_json_add_number(proposed_args, "target_total_periods", (double)new_ttp);
    csilk_json_add_string(proposed_args, "note", new_note);

    csilk_json_t* diff = csilk_json_array();
    ai_tool_diff_add(diff, "name", "计划名称", cur_name, new_name, false);
    ai_tool_diff_add_num(diff, "amount", "每期定投额", cur_amt, new_amt, "¥", 2, true);
    ai_tool_diff_add(diff, "frequency", "定投周期", cur_freq, new_freq, false);
    ai_tool_diff_add_num(diff, "day_of_period", "扣款日", (double)cur_day, (double)new_day, "", 0, false);
    ai_tool_diff_add_num(diff, "target_profit_rate", "止盈目标率(%)", cur_tpr, new_tpr, "", 1, false);
    ai_tool_diff_add_num(
        diff, "target_total_amount", "目标总投入额", cur_tta, new_tta, "¥", 2, true);
    ai_tool_diff_add_num(diff,
                         "target_total_periods",
                         "目标总期数",
                         (double)cur_ttp,
                         (double)new_ttp,
                         "",
                         0,
                         false);
    ai_tool_diff_add(diff, "note", "备注", cur_note, new_note, false);

    if (csilk_json_array_size(diff) == 0) {
        csilk_json_free(diff);
        csilk_json_free(proposed_args);
        csilk_json_free(arr);
        return ai_tool_json_error("未检测到定投计划字段变更", 1002);
    }

    char summary[160];
    snprintf(summary, sizeof(summary), "定投计划 #%lld · %s", (long long)plan_id, cur_name);
    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "update");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "diff", diff);

    csilk_json_free(arr);

    ai_risk_level_t risk = (new_amt >= 50000.0) ? AI_RISK_HIGH : AI_RISK_MEDIUM;
    char*           out = ai_tool_propose_finalize(
        ctx, "update_dca_plan", "confirm_proposed_update_dca_plan", risk, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_update_dca_plan(const ai_tool_t*         tool,
                                      const ai_tool_context_t* ctx,
                                      const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_update_dca_plan", args);
    if (verr) {
        return verr;
    }

    char        amt_buf[64] = {0}, tta_buf[64] = {0};
    const char* amt_str = args ? db_get_decimal_str(args, "amount", amt_buf, sizeof(amt_buf)) : NULL;
    const char* tta_str =
        args ? db_get_decimal_str(args, "target_total_amount", tta_buf, sizeof(tta_buf)) : NULL;

    update_dca_plan_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = db_get_int(args, "ledger_id"),
        .id = db_get_int(args, "id"),
        .target_asset_id = db_get_int(args, "target_asset_id"),
        .funding_asset_id = db_get_int(args, "funding_asset_id"),
        .name = csilk_json_get_string(args, "name"),
        .frequency = csilk_json_get_string(args, "frequency"),
        .day_of_period = (int)db_get_int(args, "day_of_period"),
        .amount = db_get_num(args, "amount"),
        .amount_str = amt_str,
        .target_profit_rate = db_get_num(args, "target_profit_rate"),
        .target_total_amount = db_get_num(args, "target_total_amount"),
        .target_total_amount_str = tta_str,
        .target_total_periods = (int)db_get_int(args, "target_total_periods"),
        .note = csilk_json_get_string(args, "note"),
    };
    dca_usecase_result_t dres = {0};
    if (dca_usecase_update_plan(ctx->pool, &cmd, &dres) != 0 || dres.code != 0) {
        return ai_tool_json_error(dres.message[0] ? dres.message : "更新定投计划失败",
                                  dres.code ? dres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)cmd.id);
    csilk_json_add_string(res, "message", "定投计划已更新");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_toggle_dca_plan(const ai_tool_t*         tool,
                             const ai_tool_context_t* ctx,
                             const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t     plan_id = args ? db_get_int(args, "plan_id") : 0;
    const char* new_status = args ? csilk_json_get_string(args, "status") : NULL;
    if (plan_id <= 0 || !new_status ||
        (strcmp(new_status, "active") != 0 && strcmp(new_status, "paused") != 0 &&
         strcmp(new_status, "completed") != 0)) {
        return ai_tool_json_error("plan_id 必填，status 必须为 active / paused / completed", 1002);
    }

    int64_t              ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    dca_usecase_result_t gres = {0};
    csilk_json_t*        arr = dca_usecase_get_plan(ctx->pool, ctx->user_id, ledger_id, plan_id, &gres);
    if (!arr || csilk_json_array_size(arr) == 0) {
        if (arr) csilk_json_free(arr);
        return ai_tool_json_error("定投计划不存在", 1003);
    }
    const csilk_json_t* cur = csilk_json_array_get(arr, 0);
    int64_t             cur_lid = db_get_int(cur, "ledger_id");
    const char*         cur_name = csilk_json_get_string(cur, "name") ? csilk_json_get_string(cur, "name") : "";
    const char*         cur_status =
        csilk_json_get_string(cur, "status") ? csilk_json_get_string(cur, "status") : "active";

    if (strcmp(cur_status, new_status) == 0) {
        csilk_json_free(arr);
        return ai_tool_json_error("定投计划已处于该状态，无需变更", 1002);
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)plan_id);
    csilk_json_add_number(proposed_args, "ledger_id", (double)cur_lid);
    csilk_json_add_string(proposed_args, "status", new_status);

    csilk_json_t* diff = csilk_json_array();
    ai_tool_diff_add(diff, "status", "计划状态", cur_status, new_status, false);

    char summary[160];
    snprintf(summary, sizeof(summary), "定投计划 #%lld · %s", (long long)plan_id, cur_name);
    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "update");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "diff", diff);

    csilk_json_free(arr);

    char* out = ai_tool_propose_finalize(
        ctx, "toggle_dca_plan", "confirm_proposed_toggle_dca_plan", AI_RISK_MEDIUM, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_toggle_dca_plan(const ai_tool_t*         tool,
                                      const ai_tool_context_t* ctx,
                                      const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_toggle_dca_plan", args);
    if (verr) {
        return verr;
    }

    int64_t              plan_id = db_get_int(args, "id");
    int64_t              ledger_id = db_get_int(args, "ledger_id");
    const char*          status = csilk_json_get_string(args, "status");
    dca_usecase_result_t dres = {0};
    if (dca_usecase_set_plan_status(ctx->pool, ctx->user_id, ledger_id, plan_id, status, &dres) !=
            0 ||
        dres.code != 0) {
        return ai_tool_json_error(dres.message[0] ? dres.message : "变更定投状态失败",
                                  dres.code ? dres.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)plan_id);
    csilk_json_add_string(res, "status", status ? status : "");
    csilk_json_add_string(res, "message", "定投计划状态已更新");
    return ai_tool_json_serialize_free(res);
}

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
        if (arr) csilk_json_free(arr);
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

    char          amt_buf[64], summary[160];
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

static const ai_tool_spec_t s_dca_tool_specs[] = {
    {
        .name = "propose_create_dca_plan",
        .description = "拟创建基金/股票定投计划，匹配目标资产与扣款账户并生成确认草案；须输出 ```action "
                       "卡片（action_type: create_dca_plan）由用户确认后创建",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_MEDIUM,
        .is_mutation = true,
        .requires_id = true,
        .execute = exec_propose_create_dca_plan,
        .param_count = 11,
        .params = {
            AI_TOOL_PARAM_REQ("name", "string", "定投计划名称"),
            AI_TOOL_PARAM_REQ("amount", "number", "每期定投金额"),
            AI_TOOL_PARAM_ENUM("frequency", "定投频率：daily/weekly/biweekly/monthly", false,
                               "daily", "weekly", "biweekly", "monthly"),
            AI_TOOL_PARAM("day_of_period", "integer", "每期扣款日（周几1-7 或 几号1-28），默认 1"),
            AI_TOOL_PARAM("target_asset_id", "integer", "定投目标资产 ID"),
            AI_TOOL_PARAM("target_asset_name", "string", "定投目标资产名称"),
            AI_TOOL_PARAM("funding_asset_id", "integer", "扣款资金账户 ID"),
            AI_TOOL_PARAM("funding_asset_name", "string", "扣款资金账户名称"),
            AI_TOOL_PARAM("target_profit_rate", "number", "可选止盈收益率（%）"),
            AI_TOOL_PARAM("target_total_amount", "number", "可选累计目标金额"),
            AI_TOOL_PARAM("note", "string", "可选备注"),
        },
    },
    {
        .name = "confirm_proposed_create_dca_plan",
        .description = "用户确认创建定投计划",
        .action_type = "create_dca_plan",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .internal_only = true,
        .execute = exec_confirm_proposed_create_dca_plan,
        .param_count = 12,
        .params = {
            AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
            AI_TOOL_PARAM_REQ("target_asset_id", "integer", "目标资产 ID"),
            AI_TOOL_PARAM_REQ("funding_asset_id", "integer", "扣款账户 ID"),
            AI_TOOL_PARAM_REQ("name", "string", "名称"),
            AI_TOOL_PARAM("frequency", "string", "频率"),
            AI_TOOL_PARAM("day_of_period", "integer", "扣款日"),
            AI_TOOL_PARAM_REQ("amount", "number", "每期金额"),
            AI_TOOL_PARAM("target_profit_rate", "number", "止盈率"),
            AI_TOOL_PARAM("target_total_amount", "number", "累计目标"),
            AI_TOOL_PARAM("target_total_periods", "integer", "总期数"),
            AI_TOOL_PARAM("note", "string", "备注"),
            AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
        },
    },
    {
        .name = "propose_update_dca_plan",
        .description = "拟修改已有定投计划（金额/周期/名称/止盈率等），生成字段 Diff 确认卡片（action_type: update_dca_plan）",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_MEDIUM,
        .is_mutation = true,
        .requires_id = true,
        .execute = exec_propose_update_dca_plan,
        .param_count = 8,
        .params = {
            AI_TOOL_PARAM_REQ("plan_id", "integer", "待修改定投计划 ID"),
            AI_TOOL_PARAM("name", "string", "新名称"),
            AI_TOOL_PARAM("amount", "number", "新每期金额"),
            AI_TOOL_PARAM("frequency", "string", "新周期：daily/weekly/biweekly/monthly"),
            AI_TOOL_PARAM("day_of_period", "integer", "新扣款日"),
            AI_TOOL_PARAM("target_profit_rate", "number", "新止盈率"),
            AI_TOOL_PARAM("target_total_amount", "number", "新累计目标"),
            AI_TOOL_PARAM("note", "string", "新备注"),
        },
    },
    {
        .name = "confirm_proposed_update_dca_plan",
        .description = "用户确认更新定投计划",
        .action_type = "update_dca_plan",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .internal_only = true,
        .execute = exec_confirm_proposed_update_dca_plan,
        .param_count = 13,
        .params = {
            AI_TOOL_PARAM_REQ("id", "integer", "计划 ID"),
            AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
            AI_TOOL_PARAM_REQ("target_asset_id", "integer", "目标资产 ID"),
            AI_TOOL_PARAM_REQ("funding_asset_id", "integer", "扣款账户 ID"),
            AI_TOOL_PARAM_REQ("name", "string", "名称"),
            AI_TOOL_PARAM("frequency", "string", "频率"),
            AI_TOOL_PARAM("day_of_period", "integer", "扣款日"),
            AI_TOOL_PARAM_REQ("amount", "number", "每期金额"),
            AI_TOOL_PARAM("target_profit_rate", "number", "止盈率"),
            AI_TOOL_PARAM("target_total_amount", "number", "累计目标"),
            AI_TOOL_PARAM("target_total_periods", "integer", "总期数"),
            AI_TOOL_PARAM("note", "string", "备注"),
            AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
        },
    },
    {
        .name = "propose_toggle_dca_plan",
        .description = "拟暂停、恢复或结束指定定投计划，生成确认卡片（action_type: toggle_dca_plan）",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_MEDIUM,
        .is_mutation = true,
        .requires_id = true,
        .execute = exec_propose_toggle_dca_plan,
        .param_count = 2,
        .params = {
            AI_TOOL_PARAM_REQ("plan_id", "integer", "定投计划 ID"),
            AI_TOOL_PARAM_ENUM("status", "目标状态：active(运行) / paused(暂停) / completed(结束)", true,
                               "active", "paused", "completed"),
        },
    },
    {
        .name = "confirm_proposed_toggle_dca_plan",
        .description = "用户确认切换定投计划状态",
        .action_type = "toggle_dca_plan",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .internal_only = true,
        .execute = exec_confirm_proposed_toggle_dca_plan,
        .param_count = 4,
        .params = {
            AI_TOOL_PARAM_REQ("id", "integer", "计划 ID"),
            AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
            AI_TOOL_PARAM_REQ("status", "string", "状态"),
            AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
        },
    },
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
ai_tool_dca_register_all(void)
{
    ai_tool_register_specs(s_dca_tool_specs, sizeof(s_dca_tool_specs) / sizeof(s_dca_tool_specs[0]));
}
