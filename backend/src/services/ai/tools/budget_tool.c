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

static bool
budget_has_editor_role(csilk_db_pool_t* pool, int64_t ledger_id, int64_t user_id)
{
    if (!pool || ledger_id <= 0 || user_id <= 0) {
        return false;
    }
    char role[32] = {0};
    if (!ledger_get_user_role(pool, ledger_id, user_id, role, sizeof(role))) {
        return false;
    }
    return (strcmp(role, "owner") == 0 || strcmp(role, "editor") == 0);
}

static int
days_in_month(int y, int m)
{
    static const int mdays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) {
        return 30;
    }
    int d = mdays[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) {
        d = 29;
    }
    return d;
}

static char*
exec_get_budget_status(const ai_tool_t*         tool,
                       const ai_tool_context_t* ctx,
                       const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    int now_y = tm_now.tm_year + 1900;
    int now_m = tm_now.tm_mon + 1;
    int now_d = tm_now.tm_mday;

    int         yr = now_y, mo = now_m;
    const char* m_in = args ? csilk_json_get_string(args, "month") : NULL;
    if (m_in && m_in[0]) {
        if (sscanf(m_in, "%d-%d", &yr, &mo) != 2 || yr < 1900 || mo < 1 || mo > 12) {
            return ai_tool_json_error("invalid month format, expected YYYY-MM", 1002);
        }
    }

    double multiplier = 1.2;
    if (args && csilk_json_get(args, "multiplier")) {
        double mult_in = db_get_num(args, "multiplier");
        if (mult_in > 0.0) {
            multiplier = mult_in;
            if (multiplier < 0.5) {
                multiplier = 0.5;
            }
            if (multiplier > 3.0) {
                multiplier = 3.0;
            }
        }
    }

    double monthly_limit = args ? db_get_num(args, "monthly_budget_limit") : 0.0;

    char month_str[16], pat[32];
    snprintf(month_str, sizeof(month_str), "%04d-%02d", yr, mo);
    snprintf(pat, sizeof(pat), "%s%%", month_str);

    int    dim = days_in_month(yr, mo);
    int    elapsed_days = now_d;
    double progress = 1.0;
    if (yr < now_y || (yr == now_y && mo < now_m)) {
        elapsed_days = dim;
        progress = 1.0;
    } else if (yr > now_y || (yr == now_y && mo > now_m)) {
        elapsed_days = 0;
        progress = 0.0;
    } else {
        progress = dim > 0 ? (double)now_d / (double)dim : 1.0;
        if (progress < 0.05) {
            progress = 0.05;
        }
        if (progress > 1.0) {
            progress = 1.0;
        }
    }

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);
    csilk_json_t* cfg_budgets = mf_budget_repo_list(ctx->pool, ctx->user_id, ledger_id);
    double        cfg_total_limit = 0.0;
    if (cfg_budgets && csilk_json_is_array(cfg_budgets)) {
        size_t bn = csilk_json_array_size(cfg_budgets);
        for (size_t i = 0; i < bn; i++) {
            const csilk_json_t* b = csilk_json_array_get(cfg_budgets, i);
            if (db_get_int(b, "category_id") == 0) {
                cfg_total_limit = db_get_num(b, "monthly_limit");
                break;
            }
        }
    }

    csilk_json_t* cur_cats = mf_ai_repo_daily_expense_monthly_by_category_ledger(
        ctx->pool, ctx->user_id, ledger_id, pat);
    csilk_json_t* hist_avg = mf_ai_repo_daily_expense_hist_avg_by_category_ledger(
        ctx->pool, ctx->user_id, ledger_id, pat);

    csilk_json_t* cat_arr = csilk_json_array();
    double        spent_amount = 0.0;
    double        total_budget_amount = 0.0;
    double        total_projected_amount = 0.0;
    int           danger_count = 0;
    int           warning_count = 0;

    if (cur_cats && csilk_json_is_array(cur_cats)) {
        size_t n = csilk_json_array_size(cur_cats);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* row = csilk_json_array_get(cur_cats, i);
            const char*         et = csilk_json_get_string(row, "expense_type");
            if (et && strcmp(et, "expense") != 0) {
                continue;
            }
            const char* cname = csilk_json_get_string(row, "category_name");
            if (!cname || !cname[0]) {
                cname = "未分类";
            }
            double cur_amt = db_get_num(row, "amount");
            double avg_amt = 0.0;
            if (hist_avg && csilk_json_is_array(hist_avg)) {
                size_t hn = csilk_json_array_size(hist_avg);
                for (size_t j = 0; j < hn; j++) {
                    const csilk_json_t* h = csilk_json_array_get(hist_avg, j);
                    const char*         hname = csilk_json_get_string(h, "category_name");
                    if (hname && strcmp(hname, cname) == 0) {
                        avg_amt = db_get_num(h, "avg_amount");
                        break;
                    }
                }
            }

            double      cfg_cat_amt = 0.0;
            const char* budget_source = "historical_avg";
            if (cfg_budgets && csilk_json_is_array(cfg_budgets)) {
                size_t bn = csilk_json_array_size(cfg_budgets);
                for (size_t j = 0; j < bn; j++) {
                    const csilk_json_t* b = csilk_json_array_get(cfg_budgets, j);
                    if (db_get_int(b, "category_id") <= 0) {
                        continue;
                    }
                    const char* bname = csilk_json_get_string(b, "category_name");
                    if (bname && strcmp(bname, cname) == 0) {
                        cfg_cat_amt = db_get_num(b, "monthly_limit");
                        break;
                    }
                }
            }

            double budget_amt = 0.0;
            if (cfg_cat_amt > 0.0) {
                budget_amt = cfg_cat_amt;
                budget_source = "configured";
            } else if (avg_amt > 0.0) {
                budget_amt = avg_amt * multiplier;
            } else {
                budget_amt = (cur_amt > 0.0 && progress > 0.0) ? (cur_amt / progress) : (cur_amt * 1.5);
                if (budget_amt < cur_amt) {
                    budget_amt = cur_amt * 1.5;
                }
            }
            double projected_amt = (elapsed_days > 0 && progress > 0.0) ? (cur_amt / progress) : cur_amt;
            double      usage_pct = (budget_amt > 0.0) ? (cur_amt / budget_amt) * 100.0 : 0.0;
            double      proj_pct = (budget_amt > 0.0) ? (projected_amt / budget_amt) * 100.0 : 0.0;
            const char* risk = "safe";
            if (proj_pct >= 100.0 || usage_pct >= 100.0) {
                risk = "danger";
                danger_count++;
            } else if (proj_pct >= 80.0 || usage_pct >= 80.0) {
                risk = "warning";
                warning_count++;
            }

            csilk_json_t* item = csilk_json_object();
            csilk_json_add_string(item, "category_name", cname);
            csilk_json_add_string(item, "budget_source", budget_source);
            csilk_json_add_number(item, "spent_amount", cur_amt);
            csilk_json_add_number(item, "hist_avg_amount", avg_amt);
            csilk_json_add_number(item, "budget_amount", budget_amt);
            csilk_json_add_number(item, "projected_amount", projected_amt);
            csilk_json_add_number(item, "usage_pct", usage_pct);
            csilk_json_add_number(item, "projected_pct", proj_pct);
            csilk_json_add_string(item, "risk", risk);
            csilk_json_array_append(cat_arr, item);

            spent_amount += cur_amt;
            total_budget_amount += budget_amt;
            total_projected_amount += projected_amt;
        }
    }

    /* 补充已配置预算但本月尚未发生支出的分类 */
    if (cfg_budgets && csilk_json_is_array(cfg_budgets)) {
        size_t bn = csilk_json_array_size(cfg_budgets);
        size_t existing_n = csilk_json_array_size(cat_arr);
        for (size_t i = 0; i < bn; i++) {
            const csilk_json_t* b = csilk_json_array_get(cfg_budgets, i);
            int64_t             cid = db_get_int(b, "category_id");
            if (cid <= 0) {
                continue;
            }
            const char* cname = csilk_json_get_string(b, "category_name");
            if (!cname || !cname[0]) {
                continue;
            }
            bool seen = false;
            for (size_t j = 0; j < existing_n; j++) {
                const csilk_json_t* ex = csilk_json_array_get(cat_arr, j);
                const char*         ex_name = csilk_json_get_string(ex, "category_name");
                if (ex_name && strcmp(ex_name, cname) == 0) {
                    seen = true;
                    break;
                }
            }
            if (!seen) {
                double        blim = db_get_num(b, "monthly_limit");
                csilk_json_t* item = csilk_json_object();
                csilk_json_add_string(item, "category_name", cname);
                csilk_json_add_string(item, "budget_source", "configured");
                csilk_json_add_number(item, "spent_amount", 0.0);
                csilk_json_add_number(item, "hist_avg_amount", 0.0);
                csilk_json_add_number(item, "budget_amount", blim);
                csilk_json_add_number(item, "projected_amount", 0.0);
                csilk_json_add_number(item, "usage_pct", 0.0);
                csilk_json_add_number(item, "projected_pct", 0.0);
                csilk_json_add_string(item, "risk", "safe");
                csilk_json_array_append(cat_arr, item);
                total_budget_amount += blim;
            }
        }
        csilk_json_free(cfg_budgets);
    }

    if (cur_cats) {
        csilk_json_free(cur_cats);
    }
    if (hist_avg) {
        csilk_json_free(hist_avg);
    }

    size_t cat_sz = csilk_json_array_size(cat_arr);
    for (size_t i = 0; i < cat_sz; i++) {
        csilk_json_t* item = csilk_json_array_get(cat_arr, i);
        double        c_spent = db_get_num(item, "spent_amount");
        double        share_pct = (spent_amount > 0.0 && c_spent > 0.0)
                                      ? round((c_spent / spent_amount) * 10000.0) / 100.0
                                      : 0.0;
        csilk_json_add_number(item, "spent_share_pct", share_pct);
    }

    const char* total_budget_source = "historical_avg";
    if (monthly_limit > 0.0) {
        total_budget_amount = monthly_limit;
        total_budget_source = "override";
    } else if (cfg_total_limit > 0.0) {
        total_budget_amount = cfg_total_limit;
        total_budget_source = "configured";
    }

    double remaining_amount = total_budget_amount - spent_amount;
    double total_usage_pct =
        (total_budget_amount > 0.0) ? (spent_amount / total_budget_amount) * 100.0 : 0.0;
    double total_proj_pct =
        (total_budget_amount > 0.0) ? (total_projected_amount / total_budget_amount) * 100.0 : 0.0;

    int    days_left = dim - elapsed_days;
    double suggested_daily_limit =
        (days_left > 0 && remaining_amount > 0.0) ? (remaining_amount / (double)days_left) : 0.0;

    const char* overall_risk = "safe";
    if (total_proj_pct >= 100.0 || total_usage_pct >= 100.0 || danger_count > 0 ||
        remaining_amount < 0.0) {
        overall_risk = "danger";
    } else if (total_proj_pct >= 80.0 || total_usage_pct >= 80.0 || warning_count > 0) {
        overall_risk = "warning";
    }

    csilk_json_t* res = csilk_json_object();
    if (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY) {
        csilk_json_add_string(res, "privacy_mode", "ratio_only");
    }
    csilk_json_add_string(res, "month", month_str);
    csilk_json_add_string(res, "total_budget_source", total_budget_source);
    csilk_json_add_number(res, "elapsed_days", (double)elapsed_days);
    csilk_json_add_number(res, "days_in_month", (double)dim);
    csilk_json_add_number(res, "month_progress_pct", progress * 100.0);
    csilk_json_add_number(res, "multiplier", multiplier);
    csilk_json_add_number(res, "spent_amount", spent_amount);
    csilk_json_add_number(res, "total_budget_amount", total_budget_amount);
    csilk_json_add_number(res, "remaining_amount", remaining_amount);
    csilk_json_add_number(res, "projected_amount", total_projected_amount);
    csilk_json_add_number(res, "total_usage_pct", total_usage_pct);
    csilk_json_add_number(res, "total_projected_pct", total_proj_pct);
    csilk_json_add_number(res, "suggested_daily_limit_amount", suggested_daily_limit);
    csilk_json_add_string(res, "overall_risk", overall_risk);
    csilk_json_add_number(res, "danger_count", (double)danger_count);
    csilk_json_add_number(res, "warning_count", (double)warning_count);
    csilk_json_add_array(res, "categories", cat_arr);
    return ai_tool_json_serialize_free(res);
}

static char*
exec_get_dca_plans(const ai_tool_t* tool, const ai_tool_context_t* ctx, const csilk_json_t* args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* status = args ? csilk_json_get_string(args, "status") : NULL;
    if (status && !status[0]) {
        status = NULL;
    }
    int64_t ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t page = 1, page_size = 20;
    ai_tool_parse_pagination(args, 20, 100, &page, &page_size);

    int64_t       total = 0;
    csilk_json_t* plans =
        dca_usecase_list_plans(ctx->pool, ctx->user_id, ledger_id, page, page_size, status, &total);
    csilk_json_t* summary = dca_usecase_plan_summary(ctx->pool, ctx->user_id, ledger_id);

    if (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY) {
        double sum_amt = 0.0;
        if (plans && csilk_json_is_array(plans)) {
            size_t pn = csilk_json_array_size(plans);
            for (size_t i = 0; i < pn; i++) {
                double a = db_get_num(csilk_json_array_get(plans, i), "amount");
                if (a > 0.0) {
                    sum_amt += a;
                }
            }
            for (size_t i = 0; i < pn; i++) {
                csilk_json_t* it = csilk_json_array_get(plans, i);
                double        a = db_get_num(it, "amount");
                double        wp =
                    (sum_amt > 0.0 && a > 0.0) ? round((a / sum_amt) * 10000.0) / 100.0 : 0.0;
                csilk_json_add_number(it, "weight_pct", wp);
            }
        }
        csilk_json_t* res = csilk_json_object();
        csilk_json_add_string(res, "privacy_mode", "ratio_only");
        csilk_json_add_number(res, "ledger_id", (double)ledger_id);
        csilk_json_add_number(res, "total", (double)total);
        csilk_json_add_number(res, "page", (double)page);
        csilk_json_add_number(res, "page_size", (double)page_size);
        if (summary) {
            csilk_json_add_object(res, "summary", summary);
        }
        csilk_json_add_array(res, "plans", plans ? plans : csilk_json_array());
        return ai_tool_json_serialize_free(res);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "ledger_id", (double)ledger_id);
    csilk_json_add_number(res, "total", (double)total);
    csilk_json_add_number(res, "page", (double)page);
    csilk_json_add_number(res, "page_size", (double)page_size);
    if (summary) {
        csilk_json_add_object(res, "summary", summary);
    }
    csilk_json_add_array(res, "plans", plans ? plans : csilk_json_array());
    return ai_tool_json_serialize_free(res);
}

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
    double      limit = db_get_num(args, "monthly_limit");
    double      thr = db_get_num(args, "alert_threshold_pct");
    const char* note = csilk_json_get_string(args, "note");
    if (ledger_id <= 0) {
        ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);
    }
    if (!budget_has_editor_role(ctx->pool, ledger_id, ctx->user_id)) {
        return ai_tool_json_error("Forbidden: 需要账本 owner/editor 权限才能设置预算", 1004);
    }

    int64_t out_id = 0;
    if (mf_budget_repo_upsert(ctx->pool, ctx->user_id, ledger_id, cid, limit, thr, note, &out_id) !=
            0 ||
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
