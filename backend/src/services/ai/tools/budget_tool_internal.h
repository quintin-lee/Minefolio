#pragma once

#include "common/ledger_utils.h"

void mf_ai_savings_goal_tool_register_all(void);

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
