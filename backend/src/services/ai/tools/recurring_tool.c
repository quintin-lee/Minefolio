#include "services/ai/tools/recurring_tool.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/account/usecases.h"
#include "application/recurring/usecases.h"
#include "core/ledger/ledger_engine.h"
#include "core/financial/currency.h"
#include "core/financial/money.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool
is_asset_masked_for_user(void* pool, int64_t user_id, int64_t ledger_id, int64_t asset_id)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return false;
    }
    int64_t alid = 0, account_id = 0;
    if (asset_get_ledger_and_account((csilk_db_pool_t*)pool, asset_id, &alid, &account_id) != 0 ||
        account_id <= 0) {
        return false;
    }
    int64_t eff_lid = alid > 0 ? alid : ledger_id;
    if (eff_lid <= 0) {
        return false;
    }
    char role[32] = {0};
    if (!ledger_get_user_role((csilk_db_pool_t*)pool, eff_lid, user_id, role, sizeof(role)) ||
        strcmp(role, "owner") == 0) {
        return false;
    }
    csilk_json_t* perm =
        account_perm_get((csilk_db_pool_t*)pool, eff_lid, account_id, user_id);
    bool masked = false;
    if (perm && csilk_json_is_array(perm) && csilk_json_array_size(perm) > 0) {
        const csilk_json_t* row = csilk_json_array_get(perm, 0);
        if (db_get_int(row, "mask_balance") != 0) {
            masked = true;
        }
    }
    if (perm) {
        csilk_json_free(perm);
    }
    return masked;
}

static void
redact_json_field_if_present(csilk_json_t* obj, const char* key)
{
    csilk_json_t* v = obj ? csilk_json_get(obj, key) : NULL;
    if (v && csilk_json_is_string(v)) {
        csilk_json_set_string(v, "***");
    }
}

static void
mask_bills_array(void* pool, int64_t user_id, int64_t ledger_id, csilk_json_t* bills)
{
    if (!bills || !csilk_json_is_array(bills)) {
        return;
    }
    size_t n = csilk_json_array_size(bills);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* b = csilk_json_array_get(bills, i);
        int64_t       fid = db_get_int(b, "funding_asset_id");
        int64_t       lid = db_get_int(b, "liability_asset_id");
        if (is_asset_masked_for_user(pool, user_id, ledger_id, fid) ||
            is_asset_masked_for_user(pool, user_id, ledger_id, lid)) {
            csilk_json_add_bool(b, "masked", true);
            redact_json_field_if_present(b, "amount");
            redact_json_field_if_present(b, "remaining_principal");
            redact_json_field_if_present(b, "suggested_amount");
            csilk_json_t* pv = csilk_json_get(b, "next_period_preview");
            if (pv && csilk_json_is_object(pv)) {
                redact_json_field_if_present(pv, "principal_amount");
                redact_json_field_if_present(pv, "interest_amount");
                redact_json_field_if_present(pv, "fee_amount");
                redact_json_field_if_present(pv, "total_amount");
            }
        }
    }
}

static void
mask_occurrences_array(void* pool, int64_t user_id, int64_t ledger_id, csilk_json_t* occs)
{
    if (!occs || !csilk_json_is_array(occs)) {
        return;
    }
    size_t n = csilk_json_array_size(occs);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* o = csilk_json_array_get(occs, i);
        int64_t       fid = db_get_int(o, "funding_asset_id");
        int64_t       lid = db_get_int(o, "liability_asset_id");
        if (is_asset_masked_for_user(pool, user_id, ledger_id, fid) ||
            is_asset_masked_for_user(pool, user_id, ledger_id, lid)) {
            csilk_json_add_bool(o, "masked", true);
            redact_json_field_if_present(o, "principal_amount");
            redact_json_field_if_present(o, "interest_amount");
            redact_json_field_if_present(o, "fee_amount");
            redact_json_field_if_present(o, "total_amount");
            redact_json_field_if_present(o, "actual_amount");
            redact_json_field_if_present(o, "suggested_amount");
        }
    }
}

static bool
match_asset(const csilk_json_t* assets,
            int64_t             provided_id,
            const char*         provided_name,
            int64_t*            out_id,
            char*               out_name,
            size_t              out_sz,
            char*               out_cur,
            size_t              cur_sz)
{
    if (out_id) *out_id = 0;
    if (out_name && out_sz > 0) out_name[0] = '\0';
    if (out_cur && cur_sz > 0) out_cur[0] = '\0';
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
                const char* cur = csilk_json_get_string(it, "currency");
                if (out_name && out_sz > 0) snprintf(out_name, out_sz, "%s", nm ? nm : "");
                if (out_cur && cur_sz > 0) snprintf(out_cur, cur_sz, "%s", cur && cur[0] ? cur : "CNY");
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
                const char* cur = csilk_json_get_string(it, "currency");
                if (out_name && out_sz > 0) snprintf(out_name, out_sz, "%s", nm);
                if (out_cur && cur_sz > 0) snprintf(out_cur, cur_sz, "%s", cur && cur[0] ? cur : "CNY");
                return true;
            }
        }
    }
    return false;
}

static void
add_days_ymd(const char* ymd, int delta, char* out, size_t cap)
{
    int y = 2026, m = 1, d = 1;
    if (ymd && sscanf(ymd, "%d-%d-%d", &y, &m, &d) == 3) {
        struct tm tm_v = {0};
        tm_v.tm_year = y - 1900;
        tm_v.tm_mon = m - 1;
        tm_v.tm_mday = d + delta;
        tm_v.tm_hour = 12;
        mktime(&tm_v);
        snprintf(out, cap, "%04d-%02d-%02d", tm_v.tm_year + 1900, tm_v.tm_mon + 1, tm_v.tm_mday);
    } else {
        snprintf(out, cap, "%s", ymd ? ymd : "2026-01-01");
    }
}

static char*
exec_get_recurring_bills(const ai_tool_t*         tool,
                         const ai_tool_context_t* ctx,
                         const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }
    int64_t     ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);
    const char* bill_type = args ? csilk_json_get_string(args, "bill_type") : NULL;
    const char* status = args ? csilk_json_get_string(args, "status") : NULL;
    int64_t     page = 1, page_size = 50;
    ai_tool_parse_pagination(args, 50, 100, &page, &page_size);

    csilk_json_t*              bills = NULL;
    int64_t                    total = 0;
    recurring_usecase_result_t rres = {0};
    if (recurring_usecase_list(ctx->pool,
                               ctx->user_id,
                               ledger_id,
                               bill_type,
                               status,
                               page,
                               page_size,
                               &bills,
                               &total,
                               &rres) != 0) {
        return ai_tool_json_error(rres.message[0] ? rres.message : "查询周期账单失败", rres.code);
    }
    mask_bills_array(ctx->pool, ctx->user_id, ledger_id, bills);

    csilk_json_t*              pending = NULL;
    recurring_usecase_result_t pres = {0};
    if (recurring_usecase_list_pending(ctx->pool, ctx->user_id, ledger_id, &pending, &pres) == 0 &&
        pending) {
        mask_occurrences_array(ctx->pool, ctx->user_id, ledger_id, pending);
    } else {
        pending = csilk_json_array();
    }

    char today_ymd[16], end_ymd[16], projected_total[64] = "0.00";
    ai_tool_today_str(today_ymd, sizeof(today_ymd));
    add_days_ymd(today_ymd, 30, end_ymd, sizeof(end_ymd));
    csilk_json_t* events = NULL;
    csilk_json_t* shortfalls = NULL;
    recurring_usecase_build_calendar_outflows(ctx->pool,
                                              ctx->user_id,
                                              ledger_id,
                                              today_ymd,
                                              end_ymd,
                                              30,
                                              &events,
                                              projected_total,
                                              sizeof(projected_total),
                                              &shortfalls);

    csilk_json_t* out = csilk_json_object();
    csilk_json_add_int(out, "ledger_id", (int)ledger_id);
    csilk_json_add_int(out, "total", (int)total);
    csilk_json_add_array(out, "items", bills ? bills : csilk_json_array());
    csilk_json_add_array(out, "pending_occurrences", pending);
    csilk_json_add_string(out, "projected_outflow_30d", projected_total);
    csilk_json_add_array(out, "upcoming_outflows_30d", events ? events : csilk_json_array());
    csilk_json_add_array(out, "shortfall_warnings", shortfalls ? shortfalls : csilk_json_array());
    return ai_tool_json_serialize_free(out);
}

static char*
exec_propose_recurring_bill(const ai_tool_t*         tool,
                            const ai_tool_context_t* ctx,
                            const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }
    const char* name = args ? csilk_json_get_string(args, "name") : NULL;
    const char* bill_type = args ? csilk_json_get_string(args, "bill_type") : NULL;
    const char* freq = args ? csilk_json_get_string(args, "frequency") : NULL;
    const char* start_date = args ? csilk_json_get_string(args, "start_date") : NULL;
    const char* amort_method = args ? csilk_json_get_string(args, "amortization_method") : NULL;
    const char* note = args ? csilk_json_get_string(args, "note") : NULL;
    char        amt_buf[64] = {0}, rem_buf[64] = {0}, rate_buf[64] = {0};
    const char* amt_str = args ? db_get_decimal_str(args, "amount", amt_buf, sizeof(amt_buf)) : NULL;
    const char* rem_str =
        args ? db_get_decimal_str(args, "remaining_principal", rem_buf, sizeof(rem_buf)) : NULL;
    const char* rate_str =
        args ? db_get_decimal_str(args, "annual_rate_pct", rate_buf, sizeof(rate_buf)) : NULL;

    if (!name || !name[0]) {
        return ai_tool_json_error("周期账单名称不能为空", 1002);
    }
    if (!bill_type || !bill_type[0]) {
        return ai_tool_json_error("bill_type 不能为空", 1002);
    }
    if (!amt_str || !amt_str[0]) {
        amt_str = "0.00";
    }
    char today_ymd[16];
    ai_tool_today_str(today_ymd, sizeof(today_ymd));
    if (!start_date || !start_date[0]) {
        start_date = today_ymd;
    }
    if (!freq || !freq[0]) {
        freq = "monthly";
    }

    int64_t       ledger_hint = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t       total_assets = 0;
    csilk_json_t* assets = mf_ai_repo_asset_list_ledger(
        ctx->pool, ctx->user_id, ledger_hint, 1, 200, NULL, &total_assets);

    int64_t     fund_id_in = args ? db_get_int(args, "funding_asset_id") : 0;
    const char* fund_name_in = args ? csilk_json_get_string(args, "funding_asset_name") : NULL;
    int64_t     lia_id_in = args ? db_get_int(args, "liability_asset_id") : 0;
    const char* lia_name_in = args ? csilk_json_get_string(args, "liability_asset_name") : NULL;

    int64_t fund_id = 0, lia_id = 0;
    char    fund_name[128] = {0}, lia_name[128] = {0}, fund_cur[16] = "CNY";
    if (!match_asset(
            assets, fund_id_in, fund_name_in, &fund_id, fund_name, sizeof(fund_name), fund_cur, sizeof(fund_cur))) {
        if (assets) csilk_json_free(assets);
        return ai_tool_json_error("未匹配到付款资金账户，请指定 funding_asset_id 或 funding_asset_name", 1003);
    }
    if (lia_id_in > 0 || (lia_name_in && lia_name_in[0])) {
        if (!match_asset(assets, lia_id_in, lia_name_in, &lia_id, lia_name, sizeof(lia_name), NULL, 0)) {
            if (assets) csilk_json_free(assets);
            return ai_tool_json_error("未匹配到负债目标账户，请确认 liability_asset_id 或名称", 1003);
        }
    }
    if (assets) csilk_json_free(assets);

    int64_t f_lid = 0, l_lid = 0;
    asset_get_ledger_and_account((csilk_db_pool_t*)ctx->pool, fund_id, &f_lid, NULL);
    int64_t eff_lid = f_lid > 0 ? f_lid : ai_tool_resolve_ledger_id(ctx, args, true);
    char*   gerr = ai_tool_guard_asset_access(ctx, args, eff_lid, fund_id);
    if (gerr) return gerr;
    if (lia_id > 0) {
        asset_get_ledger_and_account((csilk_db_pool_t*)ctx->pool, lia_id, &l_lid, NULL);
        if (l_lid > 0 && f_lid > 0 && l_lid != f_lid) {
            return ai_tool_json_error("付款账户与负债账户须属于同一账本", 1004);
        }
        gerr = ai_tool_guard_asset_access(ctx, args, eff_lid, lia_id);
        if (gerr) return gerr;
    }

    const char* cur_in = args ? csilk_json_get_string(args, "currency") : NULL;
    const char* currency = (cur_in && cur_in[0]) ? cur_in : fund_cur;
    currency_t  cur = currency_from_str(currency);
    if (!currency_is_valid(cur)) {
        return ai_tool_json_error("不支持的币种代码", 1002);
    }
    money_t amt_m = money_zero(cur);
    if (mf_parse_money_str(amt_str, cur, &amt_m) != 0) {
        return ai_tool_json_error("金额格式非法", 1002);
    }

    int day_of_period =
        (args && csilk_json_get(args, "day_of_period")) ? (int)db_get_int(args, "day_of_period") : 1;
    int64_t cat_id = args ? db_get_int(args, "category_id") : 0;
    int     total_periods = args ? (int)db_get_int(args, "total_periods") : 0;
    int     completed_periods = args ? (int)db_get_int(args, "completed_periods") : 0;
    int     lead_days = (args && csilk_json_get(args, "lead_days")) ? (int)db_get_int(args, "lead_days") : 3;
    bool    auto_post = args ? (db_get_bool(args, "auto_post") != 0) : false;
    if (strcmp(bill_type, "credit_card_bill") == 0) {
        auto_post = false;
    }

    csilk_json_t* proposed = csilk_json_object();
    csilk_json_add_int(proposed, "ledger_id", (int)eff_lid);
    csilk_json_add_string(proposed, "name", name);
    csilk_json_add_string(proposed, "bill_type", bill_type);
    csilk_json_add_int(proposed, "funding_asset_id", (int)fund_id);
    if (lia_id > 0) csilk_json_add_int(proposed, "liability_asset_id", (int)lia_id);
    if (cat_id > 0) csilk_json_add_int(proposed, "category_id", (int)cat_id);
    csilk_json_add_string(proposed, "currency", currency);
    csilk_json_add_string(proposed, "amount", amt_str);
    if (rem_str && rem_str[0]) csilk_json_add_string(proposed, "remaining_principal", rem_str);
    csilk_json_add_string(proposed, "amortization_method",
                          amort_method && amort_method[0] ? amort_method : "none");
    csilk_json_add_string(proposed, "annual_rate_pct", rate_str && rate_str[0] ? rate_str : "0");
    csilk_json_add_int(proposed, "total_periods", total_periods);
    csilk_json_add_int(proposed, "completed_periods", completed_periods);
    csilk_json_add_string(proposed, "frequency", freq);
    csilk_json_add_int(proposed, "day_of_period", day_of_period);
    csilk_json_add_string(proposed, "start_date", start_date);
    csilk_json_add_int(proposed, "lead_days", lead_days);
    csilk_json_add_bool(proposed, "auto_post", auto_post);
    if (note && note[0]) csilk_json_add_string(proposed, "note", note);

    char amt_disp[96], day_disp[32];
    snprintf(amt_disp, sizeof(amt_disp), "%s %s / %s", currency, amt_str, freq);
    snprintf(day_disp, sizeof(day_disp), "%d", day_of_period);

    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "账单名称", name, false);
    ai_tool_detail_add(details, "账单类型", bill_type, false);
    ai_tool_detail_add(details, "基准金额", amt_disp, true);
    ai_tool_detail_add(details, "付款账户", fund_name, false);
    if (lia_name[0]) ai_tool_detail_add(details, "负债目标", lia_name, false);
    ai_tool_detail_add(details, "账单日", day_disp, false);
    ai_tool_detail_add(details, "首期起算日", start_date, false);

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "create");
    csilk_json_add_string(extra, "target_summary", name);
    csilk_json_add_array(extra, "target_details", details);

    money_t         high_thresh = money_zero(cur);
    mf_parse_money_str("50000", cur, &high_thresh);
    ai_risk_level_t risk = (money_cmp(amt_m, high_thresh) >= 0) ? AI_RISK_HIGH : AI_RISK_MEDIUM;
    char*           out = ai_tool_propose_finalize(
        ctx, "create_recurring_bill", "confirm_proposed_recurring_bill", risk, proposed, extra);
    csilk_json_free(proposed);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_recurring_bill(const ai_tool_t*         tool,
                                     const ai_tool_context_t* ctx,
                                     const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_recurring_bill", args);
    if (verr) {
        return verr;
    }

    char        amt_buf[64] = {0}, rem_buf[64] = {0}, rate_buf[64] = {0};
    const char* amt_str = args ? db_get_decimal_str(args, "amount", amt_buf, sizeof(amt_buf)) : NULL;
    const char* rem_str =
        args ? db_get_decimal_str(args, "remaining_principal", rem_buf, sizeof(rem_buf)) : NULL;
    const char* rate_str =
        args ? db_get_decimal_str(args, "annual_rate_pct", rate_buf, sizeof(rate_buf)) : NULL;

    create_recurring_bill_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = db_get_int(args, "ledger_id"),
        .funding_asset_id = db_get_int(args, "funding_asset_id"),
        .liability_asset_id = db_get_int(args, "liability_asset_id"),
        .category_id = db_get_int(args, "category_id"),
        .name = csilk_json_get_string(args, "name"),
        .bill_type = csilk_json_get_string(args, "bill_type"),
        .currency = csilk_json_get_string(args, "currency"),
        .amount_str = amt_str,
        .remaining_principal_str = rem_str,
        .amortization_method = csilk_json_get_string(args, "amortization_method"),
        .annual_rate_pct_str = rate_str,
        .total_periods = (int)db_get_int(args, "total_periods"),
        .completed_periods = (int)db_get_int(args, "completed_periods"),
        .frequency = csilk_json_get_string(args, "frequency"),
        .day_of_period =
            csilk_json_get(args, "day_of_period") ? (int)db_get_int(args, "day_of_period") : 1,
        .start_date = csilk_json_get_string(args, "start_date"),
        .lead_days = csilk_json_get(args, "lead_days") ? (int)db_get_int(args, "lead_days") : 3,
        .auto_post = db_get_bool(args, "auto_post") != 0,
        .note = csilk_json_get_string(args, "note"),
    };

    csilk_json_t*              resp = NULL;
    recurring_usecase_result_t rres = {0};
    if (recurring_usecase_create(ctx->pool, &cmd, &resp, &rres) != 0 || !resp) {
        if (resp) csilk_json_free(resp);
        return ai_tool_json_error(rres.message[0] ? rres.message : "创建周期账单失败",
                                  rres.code ? rres.code : 1002);
    }

    csilk_json_t* out = csilk_json_object();
    csilk_json_add_bool(out, "success", true);
    csilk_json_add_object(out, "bill", resp);
    return ai_tool_json_serialize_free(out);
}

static const ai_tool_spec_t s_recurring_tool_specs[] = {
    {
        .name = "get_recurring_bills",
        .description = "查询当前账本的周期账单、订阅、房贷/分期摊还计划、待确认账单以及未来 30 天支出与余额缺口预警。",
        .permission = AI_PERM_READ,
        .risk = AI_RISK_LOW,
        .is_mutation = false,
        .execute = exec_get_recurring_bills,
        .param_count = 5,
        .params = {
            AI_TOOL_PARAM("ledger_id", "integer", "可选账本 ID"),
            AI_TOOL_PARAM("bill_type", "string", "按类型筛选：subscription/recurring_expense/loan/installment/credit_card_bill"),
            AI_TOOL_PARAM("status", "string", "按状态筛选：active/paused/completed/archived"),
            AI_TOOL_PARAM("page", "integer", "页码，默认 1"),
            AI_TOOL_PARAM("page_size", "integer", "每页条数，默认 50"),
        },
    },
    {
        .name = "propose_recurring_bill",
        .description = "拟创建周期账单、订阅、信用卡账单提醒或贷款/分期摊还计划，生成确认卡片（action_type: create_recurring_bill）。",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_MEDIUM,
        .is_mutation = true,
        .requires_id = true,
        .execute = exec_propose_recurring_bill,
        .param_count = 16,
        .params = {
            AI_TOOL_PARAM_REQ("name", "string", "账单名称，如 房贷月供 / GitHub Copilot"),
            AI_TOOL_PARAM_ENUM("bill_type", "账单类型", true, "subscription", "recurring_expense",
                               "loan", "installment", "credit_card_bill"),
            AI_TOOL_PARAM("amount", "string", "固定金额、贷款原始本金，或信用卡默认参考额"),
            AI_TOOL_PARAM("funding_asset_id", "integer", "付款资金账户资产 ID"),
            AI_TOOL_PARAM("funding_asset_name", "string", "付款资金账户名称"),
            AI_TOOL_PARAM("liability_asset_id", "integer", "关联负债账户资产 ID（贷款/分期/信用卡必填）"),
            AI_TOOL_PARAM("liability_asset_name", "string", "关联负债账户名称"),
            AI_TOOL_PARAM("category_id", "integer", "消费分类 ID"),
            AI_TOOL_PARAM("amortization_method", "string", "摊还方式：none/equal_installment/equal_principal/interest_only/fixed_fee_installment"),
            AI_TOOL_PARAM("annual_rate_pct", "string", "年化利率(%) 或每期固定手续费率"),
            AI_TOOL_PARAM("total_periods", "integer", "总期数（贷款/分期必填）"),
            AI_TOOL_PARAM("completed_periods", "integer", "存量贷款已还期数，默认 0"),
            AI_TOOL_PARAM("remaining_principal", "string", "可选存量剩余本金覆盖值"),
            AI_TOOL_PARAM("frequency", "string", "周期：weekly/biweekly/monthly/quarterly/semi_annual/annual"),
            AI_TOOL_PARAM("day_of_period", "integer", "账单日（1-31）"),
            AI_TOOL_PARAM("start_date", "string", "起算日期 YYYY-MM-DD，默认当天"),
        },
    },
    {
        .name = "confirm_proposed_recurring_bill",
        .description = "用户确认创建周期账单或贷款计划",
        .action_type = "create_recurring_bill",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .internal_only = true,
        .execute = exec_confirm_proposed_recurring_bill,
        .raw_schema_json =
            "{\"type\":\"object\",\"properties\":{"
            "\"ledger_id\":{\"type\":\"integer\"},"
            "\"name\":{\"type\":\"string\"},"
            "\"bill_type\":{\"type\":\"string\"},"
            "\"funding_asset_id\":{\"type\":\"integer\"},"
            "\"liability_asset_id\":{\"type\":\"integer\"},"
            "\"category_id\":{\"type\":\"integer\"},"
            "\"currency\":{\"type\":\"string\"},"
            "\"amount\":{\"type\":\"string\"},"
            "\"remaining_principal\":{\"type\":\"string\"},"
            "\"amortization_method\":{\"type\":\"string\"},"
            "\"annual_rate_pct\":{\"type\":\"string\"},"
            "\"total_periods\":{\"type\":\"integer\"},"
            "\"completed_periods\":{\"type\":\"integer\"},"
            "\"frequency\":{\"type\":\"string\"},"
            "\"day_of_period\":{\"type\":\"integer\"},"
            "\"start_date\":{\"type\":\"string\"},"
            "\"lead_days\":{\"type\":\"integer\"},"
            "\"auto_post\":{\"type\":\"boolean\"},"
            "\"note\":{\"type\":\"string\"},"
            "\"draft_token\":{\"type\":\"string\"}"
            "},\"required\":[\"name\",\"bill_type\",\"funding_asset_id\",\"amount\",\"draft_token\"]}",
    },
};

void
ai_tool_recurring_register_all(void)
{
    ai_tool_register_specs(s_recurring_tool_specs,
                           sizeof(s_recurring_tool_specs) / sizeof(s_recurring_tool_specs[0]));
}
