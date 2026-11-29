#include "application/insight/usecases.h"
#include "application/ai/im_push_usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "domain/insight/rules.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "infrastructure/repositories/insight_repo_impl.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
set_res(insight_usecase_result_t* res, int code, const char* msg)
{
    if (!res) {
        return;
    }
    res->code = code;
    snprintf(res->message, sizeof(res->message), "%s", msg ? msg : "");
}

static void
format_date_offset(time_t base, int delta_days, char* out, size_t cap)
{
    struct tm tm_buf;
    localtime_r(&base, &tm_buf);
    tm_buf.tm_mday += delta_days;
    mktime(&tm_buf);
    snprintf(out,
             cap,
             "%04d-%02d-%02d",
             tm_buf.tm_year + 1900,
             tm_buf.tm_mon + 1,
             tm_buf.tm_mday);
}

static int
days_between_dates(const char* older_ymd, const char* newer_ymd)
{
    int y1 = 0, m1 = 0, d1 = 0, y2 = 0, m2 = 0, d2 = 0;
    if (!older_ymd || !newer_ymd ||
        sscanf(older_ymd, "%d-%d-%d", &y1, &m1, &d1) != 3 ||
        sscanf(newer_ymd, "%d-%d-%d", &y2, &m2, &d2) != 3) {
        return 9999;
    }
    struct tm t1 = {0}, t2 = {0};
    t1.tm_year = y1 - 1900;
    t1.tm_mon = m1 - 1;
    t1.tm_mday = d1;
    t2.tm_year = y2 - 1900;
    t2.tm_mon = m2 - 1;
    t2.tm_mday = d2;
    time_t a = mktime(&t1);
    time_t b = mktime(&t2);
    if (a == (time_t)-1 || b == (time_t)-1) {
        return 9999;
    }
    return (int)difftime(b, a) / 86400;
}

static int
days_in_month(int y, int m)
{
    static const int mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) {
        return 30;
    }
    int d = mdays[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) {
        d = 29;
    }
    return d;
}

static bool
schedule_due_within_7d(const mf_insight_cashflow_row_t* s,
                       const char*                      today_ymd,
                       const char*                      end_7d_ymd,
                       char*                            out_due_ymd,
                       size_t                           out_cap)
{
    if (!s || !s->start_date[0]) {
        return false;
    }
    if (s->end_date[0] && strcmp(s->end_date, today_ymd) < 0) {
        return false;
    }
    int sy = 0, sm = 0, sd = 0;
    if (sscanf(s->start_date, "%d-%d-%d", &sy, &sm, &sd) != 3) {
        return false;
    }
    if (strcmp(s->frequency, "once") == 0) {
        if (strcmp(s->start_date, today_ymd) >= 0 && strcmp(s->start_date, end_7d_ymd) <= 0) {
            snprintf(out_due_ymd, out_cap, "%s", s->start_date);
            return true;
        }
        return false;
    }

    int step_months = 1;
    if (strcmp(s->frequency, "quarterly") == 0) {
        step_months = 3;
    } else if (strcmp(s->frequency, "semi_annual") == 0) {
        step_months = 6;
    } else if (strcmp(s->frequency, "annual") == 0) {
        step_months = 12;
    }

    int ty = 0, tm = 0, td = 0;
    if (sscanf(today_ymd, "%d-%d-%d", &ty, &tm, &td) != 3) {
        return false;
    }
    int months_diff = (ty - sy) * 12 + (tm - sm);
    if (months_diff < 0) {
        months_diff = 0;
    }
    int k = months_diff / step_months;
    for (int iter = 0; iter < 3; iter++) {
        int total_m = (sy * 12 + (sm - 1)) + (k + iter) * step_months;
        int cy = (total_m / 12) & 0x1FFF;
        int cm = (total_m % 12) + 1;
        if (cy < 1900 || cy > 9999) {
            cy = 2026;
        }
        int max_d = days_in_month(cy, cm);
        int cd = (sd >= 1 && sd < max_d) ? sd : (sd >= max_d ? max_d : 1);
        char cand[32];
        snprintf(cand, sizeof(cand), "%04d-%02d-%02d", cy, cm, cd);
        if (strcmp(cand, today_ymd) >= 0 && strcmp(cand, end_7d_ymd) <= 0) {
            if (!s->end_date[0] || strcmp(cand, s->end_date) <= 0) {
                snprintf(out_due_ymd, out_cap, "%s", cand);
                return true;
            }
        }
    }
    return false;
}

static csilk_json_t*
insight_item_to_json(const mf_insight_item_t* it)
{
    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_string(obj, "fingerprint", it->fingerprint);
    csilk_json_add_string(obj, "rule_code", it->rule_code);
    csilk_json_add_string(obj, "severity", mf_insight_severity_str(it->severity));
    csilk_json_add_string(obj, "category", it->category);
    csilk_json_add_string(obj, "title", it->title);
    csilk_json_add_string(obj, "summary", it->summary);
    csilk_json_add_string(obj, "metric_label", it->metric_label);
    csilk_json_add_string(obj, "metric_value", it->metric_value);
    csilk_json_add_bool(obj, "is_amount_sensitive", it->is_amount_sensitive);
    csilk_json_add_string(obj, "action_link", it->action_link);

    csilk_json_t* act = csilk_json_object();
    csilk_json_add_string(act, "label", it->copilot_label);
    if (it->copilot_mode == MF_INSIGHT_COPILOT_WORKFLOW) {
        csilk_json_add_string(act, "mode", "workflow");
        csilk_json_add_string(act, "workflow_id", it->copilot_workflow_id);
        if (it->copilot_month[0]) {
            csilk_json_t* wp = csilk_json_object();
            csilk_json_add_string(wp, "month", it->copilot_month);
            csilk_json_add_object(act, "workflow_params", wp);
        }
    } else {
        csilk_json_add_string(act, "mode", "send");
        csilk_json_add_string(act, "prompt", it->copilot_prompt);
        if (it->copilot_page_key[0]) {
            csilk_json_t* pc = csilk_json_object();
            csilk_json_add_string(pc, "page_key", it->copilot_page_key);
            if (it->copilot_entity_type[0] && it->copilot_entity_id > 0) {
                csilk_json_add_string(pc, "entity_type", it->copilot_entity_type);
                csilk_json_add_int(pc, "entity_id", it->copilot_entity_id);
            }
            if (it->copilot_month[0]) {
                csilk_json_add_string(pc, "month", it->copilot_month);
            }
            csilk_json_add_object(act, "page_context", pc);
        }
    }
    csilk_json_add_object(obj, "copilot_action", act);
    return obj;
}

static size_t
collect_candidates(void*              pool,
                   int64_t            user_id,
                   int64_t            ledger_id,
                   const char*        today_ymd,
                   mf_insight_item_t* out_items,
                   size_t             cap)
{
    size_t    cnt = 0;
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    int    yr = tm_now.tm_year + 1900;
    int    mo = tm_now.tm_mon + 1;
    if (yr < 1900 || yr > 9999) yr = 2026;
    if (mo < 1 || mo > 12) mo = 1;
    int    mdays = days_in_month(yr, mo);
    double month_progress = (double)tm_now.tm_mday / (double)mdays;

    char cur_month[16], cur_month_start[16], hist_start[16], d7[16], d90[16], d_plus7[16],
        d_plus2[16];
    snprintf(cur_month, sizeof(cur_month), "%04d-%02d", yr, mo);
    snprintf(cur_month_start, sizeof(cur_month_start), "%04d-%02d-01", yr, mo);
    {
        struct tm tm_h = tm_now;
        tm_h.tm_mday = 1;
        tm_h.tm_mon -= 3;
        mktime(&tm_h);
        int hy = tm_h.tm_year + 1900;
        int hm = tm_h.tm_mon + 1;
        if (hy < 1900 || hy > 9999) hy = 2026;
        if (hm < 1 || hm > 12) hm = 1;
        snprintf(hist_start, sizeof(hist_start), "%04d-%02d-01", hy, hm);
    }
    format_date_offset(now, -7, d7, sizeof(d7));
    format_date_offset(now, -90, d90, sizeof(d90));
    format_date_offset(now, 7, d_plus7, sizeof(d_plus7));
    format_date_offset(now, 2, d_plus2, sizeof(d_plus2));

    /* Rule 1: Budget Pace (max 2: total 1 + worst category 1) */
    {
        double                       cur_tot = 0.0, hist_avg_tot = 0.0;
        int                          hist_months = 0;
        mf_insight_cat_budget_row_t* cats = NULL;
        size_t                       cat_n = 0;
        if (mf_insight_repo_budget_stats(pool,
                                         user_id,
                                         ledger_id,
                                         cur_month,
                                         hist_start,
                                         cur_month_start,
                                         &cur_tot,
                                         &hist_avg_tot,
                                         &hist_months,
                                         &cats,
                                         &cat_n) == 0) {
            csilk_json_t* cfg_budgets = mf_budget_repo_list(pool, user_id, ledger_id);
            double        cfg_tot_limit = 0.0;
            if (cfg_budgets && csilk_json_is_array(cfg_budgets)) {
                size_t bn = csilk_json_array_size(cfg_budgets);
                for (size_t i = 0; i < bn; i++) {
                    const csilk_json_t* b = csilk_json_array_get(cfg_budgets, i);
                    if (db_get_int(b, "category_id") == 0) {
                        cfg_tot_limit = db_get_num(b, "monthly_limit");
                        break;
                    }
                }
            }

            double                baseline = (cfg_tot_limit > 0.0) ? cfg_tot_limit : (hist_avg_tot * 1.2);
            int                   eff_hist_months = (cfg_tot_limit > 0.0 && hist_months < 1) ? 1 : hist_months;
            mf_insight_severity_t sev =
                mf_insight_eval_budget_severity(cur_tot, baseline, month_progress, eff_hist_months);
            if (sev != MF_INSIGHT_SEV_NONE && cnt < cap) {
                double             pct = (cur_tot / baseline) * 100.0;
                mf_insight_item_t* it = &out_items[cnt++];
                memset(it, 0, sizeof(*it));
                snprintf(
                    it->fingerprint, sizeof(it->fingerprint), "budget_pace:total:%s", cur_month);
                snprintf(it->rule_code, sizeof(it->rule_code), "budget_pace");
                it->severity = sev;
                it->rule_priority = 5;
                it->deviation_score = pct;
                snprintf(it->category, sizeof(it->category), "budget");
                snprintf(it->title,
                         sizeof(it->title),
                         sev == MF_INSIGHT_SEV_CRITICAL
                             ? (cfg_tot_limit > 0.0 ? "本月总支出已超月度预算上限" : "本月总支出已超参考基线")
                             : "本月消费流速偏快");
                if (cfg_tot_limit > 0.0) {
                    snprintf(it->summary,
                             sizeof(it->summary),
                             "%s 月已支出达已设月度总预算（%.2f）的 %.1f%%。",
                             cur_month,
                             cfg_tot_limit,
                             pct);
                    snprintf(it->metric_label, sizeof(it->metric_label), "预算消耗");
                } else {
                    snprintf(it->summary,
                             sizeof(it->summary),
                             "%s 月已支出达参考基线（近 %d 个月均值的 1.2 倍）的 %.1f%%。",
                             cur_month,
                             hist_months,
                             pct);
                    snprintf(it->metric_label, sizeof(it->metric_label), "基线消耗");
                }
                snprintf(it->metric_value, sizeof(it->metric_value), "%.1f%%", pct);
                it->is_amount_sensitive = false;
                snprintf(it->action_link,
                         sizeof(it->action_link),
                         "minefolio://daily-expenses?month=%s",
                         cur_month);
                it->copilot_mode = MF_INSIGHT_COPILOT_WORKFLOW;
                snprintf(it->copilot_label, sizeof(it->copilot_label), "运行预算预警分析");
                snprintf(it->copilot_workflow_id, sizeof(it->copilot_workflow_id), "wf_budget_guard");
                snprintf(it->copilot_month, sizeof(it->copilot_month), "%s", cur_month);
            }

            /* Worst category */
            int                   best_idx = -1;
            double                best_ratio = 0.0;
            bool                  best_from_cfg = false;
            mf_insight_severity_t best_sev = MF_INSIGHT_SEV_NONE;
            for (size_t i = 0; i < cat_n; i++) {
                double cfg_cat_limit = 0.0;
                if (cfg_budgets && csilk_json_is_array(cfg_budgets)) {
                    size_t bn = csilk_json_array_size(cfg_budgets);
                    for (size_t j = 0; j < bn; j++) {
                        const csilk_json_t* b = csilk_json_array_get(cfg_budgets, j);
                        if (db_get_int(b, "category_id") == cats[i].category_id) {
                            cfg_cat_limit = db_get_num(b, "monthly_limit");
                            break;
                        }
                    }
                }
                double cat_base =
                    (cfg_cat_limit > 0.0) ? cfg_cat_limit : (cats[i].hist_avg_amount * 1.2);
                int cat_hm = (cfg_cat_limit > 0.0 && cats[i].hist_months < 1) ? 1 : cats[i].hist_months;
                mf_insight_severity_t csev = mf_insight_eval_budget_severity(
                    cats[i].current_amount, cat_base, month_progress, cat_hm);
                if (csev != MF_INSIGHT_SEV_NONE && cat_base > 0.0) {
                    double r = cats[i].current_amount / cat_base;
                    if (best_idx < 0 || csev > best_sev || (csev == best_sev && r > best_ratio)) {
                        best_idx = (int)i;
                        best_ratio = r;
                        best_from_cfg = (cfg_cat_limit > 0.0);
                        best_sev = csev;
                    }
                }
            }
            if (best_idx >= 0 && cnt < cap) {
                const mf_insight_cat_budget_row_t* c = &cats[best_idx];
                mf_insight_item_t*                 it = &out_items[cnt++];
                memset(it, 0, sizeof(*it));
                snprintf(it->fingerprint,
                         sizeof(it->fingerprint),
                         "budget_pace:cat:%lld:%s",
                         (long long)c->category_id,
                         cur_month);
                snprintf(it->rule_code, sizeof(it->rule_code), "budget_pace");
                it->severity = best_sev;
                it->rule_priority = 5;
                it->deviation_score = best_ratio * 100.0;
                snprintf(it->category, sizeof(it->category), "budget");
                snprintf(it->title, sizeof(it->title), "「%s」支出增速偏高", c->category_name);
                snprintf(it->summary,
                         sizeof(it->summary),
                         best_from_cfg
                             ? "%s 月「%s」已消耗分类月度预算的 %.1f%%，建议及时控制支出。"
                             : "%s 月「%s」已消耗参考基线的 %.1f%%，建议复盘近期该类消费。",
                         cur_month,
                         c->category_name,
                         best_ratio * 100.0);
                snprintf(it->metric_label, sizeof(it->metric_label), best_from_cfg ? "预算占比" : "类别占比");
                snprintf(it->metric_value, sizeof(it->metric_value), "%.1f%%", best_ratio * 100.0);
                it->is_amount_sensitive = false;
                snprintf(it->action_link,
                         sizeof(it->action_link),
                         "minefolio://daily-expenses?month=%s",
                         cur_month);
                it->copilot_mode = MF_INSIGHT_COPILOT_WORKFLOW;
                snprintf(it->copilot_label, sizeof(it->copilot_label), "查看预算守卫报告");
                snprintf(it->copilot_workflow_id, sizeof(it->copilot_workflow_id), "wf_budget_guard");
                snprintf(it->copilot_month, sizeof(it->copilot_month), "%s", cur_month);
            }
            if (cfg_budgets) {
                csilk_json_free(cfg_budgets);
            }
            free(cats);
        }
    }

    /* Rule 2: Anomaly & Duplicate Expense (max 2 + 2) */
    {
        mf_insight_expense_row_t* rows = NULL;
        size_t                    rn = 0;
        if (mf_insight_repo_recent_expenses(pool, user_id, ledger_id, d7, d90, &rows, &rn) == 0 &&
            rn > 0) {
            int anom_emitted = 0;
            for (size_t i = 0; i < rn && anom_emitted < 2 && cnt < cap; i++) {
                mf_insight_severity_t asev = mf_insight_eval_anomaly_severity(
                    rows[i].amount, rows[i].cat_avg_90d, rows[i].cat_samples_90d);
                if (asev != MF_INSIGHT_SEV_NONE) {
                    double             ratio = rows[i].amount / rows[i].cat_avg_90d;
                    mf_insight_item_t* it = &out_items[cnt++];
                    memset(it, 0, sizeof(*it));
                    snprintf(it->fingerprint,
                             sizeof(it->fingerprint),
                             "anomaly_exp:%lld",
                             (long long)rows[i].expense_id);
                    snprintf(it->rule_code, sizeof(it->rule_code), "anomaly_expense");
                    it->severity = asev;
                    it->rule_priority = 4;
                    it->deviation_score = ratio * 10.0;
                    snprintf(it->category, sizeof(it->category), "spending");
                    snprintf(it->title, sizeof(it->title), "检测到异常大额消费");
                    snprintf(it->summary,
                             sizeof(it->summary),
                             "%s 在「%s」消费 ¥%.2f，约为近 90 天同类均值的 %.1f 倍。",
                             rows[i].expense_date,
                             rows[i].category_name,
                             rows[i].amount,
                             ratio);
                    snprintf(it->metric_label, sizeof(it->metric_label), "单笔金额");
                    snprintf(it->metric_value, sizeof(it->metric_value), "¥%.2f", rows[i].amount);
                    it->is_amount_sensitive = true;
                    snprintf(it->action_link,
                             sizeof(it->action_link),
                             "minefolio://daily-expenses?month=%s",
                             cur_month);
                    it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
                    snprintf(it->copilot_label, sizeof(it->copilot_label), "让 Copilot 核查该消费");
                    snprintf(it->copilot_prompt,
                             sizeof(it->copilot_prompt),
                             "帮我核查 %s 这笔「%s」支出（¥%.2f）是否异常并评估对本月预算的影响",
                             rows[i].expense_date,
                             rows[i].category_name,
                             rows[i].amount);
                    snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "daily_expenses");
                    snprintf(it->copilot_month, sizeof(it->copilot_month), "%s", cur_month);
                    anom_emitted++;
                }
            }

            int dup_emitted = 0;
            for (size_t i = 0; i < rn && dup_emitted < 2 && cnt < cap; i++) {
                for (size_t j = i + 1; j < rn && dup_emitted < 2 && cnt < cap; j++) {
                    if (rows[i].category_id == rows[j].category_id &&
                        fabs(rows[i].amount - rows[j].amount) < 0.01 &&
                        abs(days_between_dates(rows[j].expense_date, rows[i].expense_date)) <= 2) {
                        int64_t min_id = rows[i].expense_id < rows[j].expense_id
                                             ? rows[i].expense_id
                                             : rows[j].expense_id;
                        int64_t max_id = rows[i].expense_id > rows[j].expense_id
                                             ? rows[i].expense_id
                                             : rows[j].expense_id;
                        mf_insight_item_t* it = &out_items[cnt++];
                        memset(it, 0, sizeof(*it));
                        snprintf(it->fingerprint,
                                 sizeof(it->fingerprint),
                                 "dup_exp:%lld:%lld",
                                 (long long)min_id,
                                 (long long)max_id);
                        snprintf(it->rule_code, sizeof(it->rule_code), "duplicate_expense");
                        it->severity = mf_insight_eval_duplicate_severity(rows[i].amount);
                        it->rule_priority = 4;
                        it->deviation_score = rows[i].amount;
                        snprintf(it->category, sizeof(it->category), "spending");
                        snprintf(it->title, sizeof(it->title), "疑似重复扣款");
                        snprintf(it->summary,
                                 sizeof(it->summary),
                                 "48 小时内在「%s」出现两笔相同金额支出（¥%.2f），请确认是否重复记账。",
                                 rows[i].category_name,
                                 rows[i].amount);
                        snprintf(it->metric_label, sizeof(it->metric_label), "重复金额");
                        snprintf(it->metric_value, sizeof(it->metric_value), "¥%.2f", rows[i].amount);
                        it->is_amount_sensitive = true;
                        snprintf(it->action_link,
                                 sizeof(it->action_link),
                                 "minefolio://daily-expenses?month=%s",
                                 cur_month);
                        it->copilot_mode = MF_INSIGHT_COPILOT_WORKFLOW;
                        snprintf(it->copilot_label, sizeof(it->copilot_label), "运行异常消费排查");
                        snprintf(it->copilot_workflow_id,
                                 sizeof(it->copilot_workflow_id),
                                 "wf_anomaly_detect");
                        dup_emitted++;
                        break;
                    }
                }
            }
            free(rows);
        }
    }

    /* Rule 3: Holding Concentration (max 1) & Drawdown (max 2) */
    {
        mf_insight_holding_row_t* holdings = NULL;
        size_t                    hn = 0;
        if (mf_insight_repo_investment_holdings(pool, user_id, ledger_id, &holdings, &hn) == 0 &&
            hn > 0) {
            double total_mv = 0.0;
            for (size_t i = 0; i < hn; i++) {
                total_mv += holdings[i].current_value_cny;
            }
            if (total_mv > 0.0) {
                int                   conc_idx = -1;
                double                conc_w = 0.0;
                mf_insight_severity_t conc_sev = MF_INSIGHT_SEV_NONE;
                for (size_t i = 0; i < hn; i++) {
                    double                w = holdings[i].current_value_cny / total_mv;
                    mf_insight_severity_t s = mf_insight_eval_concentration_severity(w, (int)hn);
                    if (s != MF_INSIGHT_SEV_NONE && (conc_idx < 0 || w > conc_w)) {
                        conc_idx = (int)i;
                        conc_w = w;
                        conc_sev = s;
                    }
                }
                if (conc_idx >= 0 && cnt < cap) {
                    const mf_insight_holding_row_t* h = &holdings[conc_idx];
                    mf_insight_item_t*              it = &out_items[cnt++];
                    memset(it, 0, sizeof(*it));
                    snprintf(it->fingerprint,
                             sizeof(it->fingerprint),
                             "holding_conc:asset:%lld",
                             (long long)h->asset_id);
                    snprintf(it->rule_code, sizeof(it->rule_code), "holding_concentration");
                    it->severity = conc_sev;
                    it->rule_priority = 3;
                    it->deviation_score = conc_w * 100.0;
                    snprintf(it->category, sizeof(it->category), "portfolio");
                    snprintf(it->title, sizeof(it->title), "单一持仓集中度偏高");
                    snprintf(it->summary,
                             sizeof(it->summary),
                             "「%s」占当前投资组合 %.1f%%，已超过 35%% 建议分散上限。",
                             h->name,
                             conc_w * 100.0);
                    snprintf(it->metric_label, sizeof(it->metric_label), "组合占比");
                    snprintf(it->metric_value, sizeof(it->metric_value), "%.1f%%", conc_w * 100.0);
                    it->is_amount_sensitive = false;
                    snprintf(it->action_link,
                             sizeof(it->action_link),
                             "minefolio://asset/%lld",
                             (long long)h->asset_id);
                    it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
                    snprintf(it->copilot_label, sizeof(it->copilot_label), "让 Copilot 诊断仓位");
                    snprintf(it->copilot_prompt,
                             sizeof(it->copilot_prompt),
                             "深度诊断持仓「%s」占比过高（%.1f%%）的风险，并给出分批再平衡建议",
                             h->name,
                             conc_w * 100.0);
                    snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "asset_detail");
                    snprintf(it->copilot_entity_type, sizeof(it->copilot_entity_type), "asset");
                    it->copilot_entity_id = h->asset_id;
                }
            }

            int dd_emitted = 0;
            for (size_t i = 0; i < hn && dd_emitted < 2 && cnt < cap; i++) {
                if (holdings[i].cost_basis_cny <= 0.0) {
                    continue;
                }
                double ret = (holdings[i].current_value_cny - holdings[i].cost_basis_cny) /
                             holdings[i].cost_basis_cny;
                mf_insight_severity_t dsev = mf_insight_eval_drawdown_severity(ret);
                if (dsev != MF_INSIGHT_SEV_NONE) {
                    mf_insight_item_t* it = &out_items[cnt++];
                    memset(it, 0, sizeof(*it));
                    snprintf(it->fingerprint,
                             sizeof(it->fingerprint),
                             "holding_dd:asset:%lld",
                             (long long)holdings[i].asset_id);
                    snprintf(it->rule_code, sizeof(it->rule_code), "holding_drawdown");
                    it->severity = dsev;
                    it->rule_priority = 3;
                    it->deviation_score = fabs(ret) * 100.0;
                    snprintf(it->category, sizeof(it->category), "portfolio");
                    snprintf(it->title, sizeof(it->title), "持仓标的回撤显著");
                    snprintf(it->summary,
                             sizeof(it->summary),
                             "「%s」当前浮亏 %.1f%%，建议复盘成本结构与持仓逻辑。",
                             holdings[i].name,
                             ret * 100.0);
                    snprintf(it->metric_label, sizeof(it->metric_label), "浮动盈亏率");
                    snprintf(it->metric_value, sizeof(it->metric_value), "%.1f%%", ret * 100.0);
                    it->is_amount_sensitive = false;
                    snprintf(it->action_link,
                             sizeof(it->action_link),
                             "minefolio://asset/%lld",
                             (long long)holdings[i].asset_id);
                    it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
                    snprintf(it->copilot_label, sizeof(it->copilot_label), "让 Copilot 复盘持仓");
                    snprintf(it->copilot_prompt,
                             sizeof(it->copilot_prompt),
                             "深度复盘「%s」当前浮亏 %.1f%% 的原因与后续仓位应对策略",
                             holdings[i].name,
                             ret * 100.0);
                    snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "asset_detail");
                    snprintf(it->copilot_entity_type, sizeof(it->copilot_entity_type), "asset");
                    it->copilot_entity_id = holdings[i].asset_id;
                    dd_emitted++;
                }
            }
            free(holdings);
        }
    }

    /* Rule 4: Upcoming 7d Cashflow Schedules & Pending DCA (max 1) */
    {
        mf_insight_cashflow_row_t* scheds = NULL;
        size_t                     sn = 0;
        int64_t                    dca_cnt = 0;
        double                     dca_amt = 0.0;
        if (mf_insight_repo_upcoming_schedules(
                pool, user_id, ledger_id, &scheds, &sn, &dca_cnt, &dca_amt) == 0) {
            int  due_cnt = 0;
            bool urgent_large = false;
            char nearest_due[16] = {0};
            snprintf(nearest_due, sizeof(nearest_due), "%s", today_ymd);
            for (size_t i = 0; i < sn; i++) {
                char due[16] = {0};
                if (schedule_due_within_7d(&scheds[i], today_ymd, d_plus7, due, sizeof(due))) {
                    if (due_cnt == 0 || strcmp(due, nearest_due) < 0) {
                        snprintf(nearest_due, sizeof(nearest_due), "%s", due);
                    }
                    if (strcmp(due, d_plus2) <= 0 && scheds[i].expected_amount >= 1000.0) {
                        urgent_large = true;
                    }
                    due_cnt++;
                }
            }
            free(scheds);

            if ((due_cnt > 0 || dca_cnt > 0) && cnt < cap) {
                mf_insight_item_t* it = &out_items[cnt++];
                memset(it, 0, sizeof(*it));
                snprintf(it->fingerprint, sizeof(it->fingerprint), "upcoming:%s", nearest_due);
                snprintf(it->rule_code, sizeof(it->rule_code), "upcoming_commitments");
                it->severity = urgent_large ? MF_INSIGHT_SEV_WARNING : MF_INSIGHT_SEV_INFO;
                it->rule_priority = 2;
                it->deviation_score = (double)(due_cnt + dca_cnt);
                snprintf(it->category, sizeof(it->category), "schedule");
                snprintf(it->title, sizeof(it->title), "近期账单与定投待办");
                snprintf(it->summary,
                         sizeof(it->summary),
                         "未来 7 天有 %d 项现金流计划到期，当前另有 %lld 笔待执行定投。",
                         due_cnt,
                         (long long)dca_cnt);
                snprintf(it->metric_label, sizeof(it->metric_label), "待处理项");
                snprintf(it->metric_value,
                         sizeof(it->metric_value),
                         "%lld 项",
                         (long long)(due_cnt + dca_cnt));
                it->is_amount_sensitive = false;
                snprintf(it->action_link, sizeof(it->action_link), "minefolio://plans");
                it->copilot_mode = MF_INSIGHT_COPILOT_WORKFLOW;
                snprintf(it->copilot_label, sizeof(it->copilot_label), "查看账单日历分析");
                snprintf(it->copilot_workflow_id, sizeof(it->copilot_workflow_id), "wf_bill_calendar");
            }
        }
    }

    /* Rule 5: Unorganized Expenses (max 1) */
    {
        mf_insight_hygiene_stats_t hs = {0};
        if (mf_insight_repo_monthly_hygiene(pool, user_id, ledger_id, cur_month, &hs) == 0 &&
            hs.total_count >= 5) {
            double untagged_ratio = (double)hs.untagged_count / (double)hs.total_count;
            double uncat_ratio = (double)hs.uncategorized_count / (double)hs.total_count;
            if ((untagged_ratio >= 0.60 || uncat_ratio >= 0.30) && cnt < cap) {
                mf_insight_item_t* it = &out_items[cnt++];
                memset(it, 0, sizeof(*it));
                snprintf(it->fingerprint, sizeof(it->fingerprint), "unorganized:%s", cur_month);
                snprintf(it->rule_code, sizeof(it->rule_code), "unorganized_expenses");
                it->severity = MF_INSIGHT_SEV_INFO;
                it->rule_priority = 1;
                it->deviation_score = untagged_ratio * 100.0;
                snprintf(it->category, sizeof(it->category), "hygiene");
                snprintf(it->title, sizeof(it->title), "本月账单有待梳理分类/标签");
                snprintf(it->summary,
                         sizeof(it->summary),
                         "%s 月共 %lld 笔支出，其中 %lld 笔未打标签、%lld 笔待细化分类。",
                         cur_month,
                         (long long)hs.total_count,
                         (long long)hs.untagged_count,
                         (long long)hs.uncategorized_count);
                snprintf(it->metric_label, sizeof(it->metric_label), "未打标占比");
                snprintf(it->metric_value, sizeof(it->metric_value), "%.0f%%", untagged_ratio * 100.0);
                it->is_amount_sensitive = false;
                snprintf(it->action_link,
                         sizeof(it->action_link),
                         "minefolio://daily-expenses?month=%s",
                         cur_month);
                it->copilot_mode = MF_INSIGHT_COPILOT_SEND;
                snprintf(it->copilot_label, sizeof(it->copilot_label), "让 Copilot 协助整理");
                snprintf(it->copilot_prompt,
                         sizeof(it->copilot_prompt),
                         "梳理 %s 月未打标和待细化分类的日常支出，给出标签与分类优化建议",
                         cur_month);
                snprintf(it->copilot_page_key, sizeof(it->copilot_page_key), "daily_expenses");
                snprintf(it->copilot_month, sizeof(it->copilot_month), "%s", cur_month);
            }
        }
    }

    return cnt;
}

int
insight_usecase_evaluate(void*                     pool,
                         int64_t                   user_id,
                         int64_t                   ledger_id,
                         csilk_json_t**            out_resp,
                         insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !out_resp) {
        set_res(out_res, 1002, "无效的请求参数");
        return -1;
    }

    time_t now = time(NULL);
    char   today_ymd[16], evaluated_at[32];
    format_date_offset(now, 0, today_ymd, sizeof(today_ymd));
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    strftime(evaluated_at, sizeof(evaluated_at), "%Y-%m-%d %H:%M:%S", &tm_buf);

    mf_insight_repo_purge_expired_dismissals(pool, user_id, ledger_id, today_ymd);

    mf_insight_item_t candidates[MF_INSIGHT_MAX_CANDIDATES];
    size_t            total_cand =
        collect_candidates(pool, user_id, ledger_id, today_ymd, candidates, MF_INSIGHT_MAX_CANDIDATES);

    mf_insight_item_t active[MF_INSIGHT_MAX_CANDIDATES];
    size_t            active_n = 0;
    size_t            dismissed_n = 0;
    for (size_t i = 0; i < total_cand; i++) {
        bool is_dis = false;
        if (mf_insight_repo_is_dismissed(
                pool, user_id, ledger_id, candidates[i].fingerprint, today_ymd, &is_dis) == 0 &&
            is_dis) {
            dismissed_n++;
        } else {
            active[active_n++] = candidates[i];
        }
    }

    size_t        returned_n = mf_insight_sort_and_cap(active, active_n, MF_INSIGHT_MAX_RETURNED);
    csilk_json_t* items_arr = csilk_json_array();
    for (size_t i = 0; i < returned_n; i++) {
        csilk_json_array_append(items_arr, insight_item_to_json(&active[i]));
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_array(resp, "items", items_arr);
    csilk_json_add_number(resp, "total_evaluated", (double)total_cand);
    csilk_json_add_number(resp, "dismissed_count", (double)dismissed_n);
    csilk_json_add_string(resp, "evaluated_at", evaluated_at);

    *out_resp = resp;
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_dismiss(void*                        pool,
                        const insight_dismiss_cmd_t* cmd,
                        csilk_json_t**               out_resp,
                        insight_usecase_result_t*    out_res)
{
    if (!pool || !cmd || cmd->user_id <= 0 || cmd->ledger_id <= 0 ||
        !mf_insight_validate_fingerprint(cmd->fingerprint) ||
        !mf_insight_validate_dismiss_days(cmd->days)) {
        set_res(out_res, 1002, "fingerprint 或静默天数非法");
        return -1;
    }
    char snooze_until[16];
    if (cmd->days == 0) {
        snprintf(snooze_until, sizeof(snooze_until), "9999-12-31");
    } else {
        format_date_offset(time(NULL), cmd->days, snooze_until, sizeof(snooze_until));
    }

    if (mf_insight_repo_upsert_dismissal(
            pool, cmd->user_id, cmd->ledger_id, cmd->fingerprint, snooze_until) != 0) {
        set_res(out_res, 500, "保存忽略记录失败");
        return -1;
    }
    if (out_resp) {
        csilk_json_t* resp = csilk_json_object();
        csilk_json_add_string(resp, "fingerprint", cmd->fingerprint);
        csilk_json_add_string(resp, "snooze_until", snooze_until);
        *out_resp = resp;
    }
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_restore_dismissals(void*                     pool,
                                   int64_t                   user_id,
                                   int64_t                   ledger_id,
                                   const char*               fingerprint,
                                   int64_t*                  out_restored,
                                   insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0) {
        set_res(out_res, 1002, "无效的参数");
        return -1;
    }
    if (fingerprint && fingerprint[0] && !mf_insight_validate_fingerprint(fingerprint)) {
        set_res(out_res, 1002, "fingerprint 格式非法");
        return -1;
    }
    if (mf_insight_repo_delete_dismissals(pool, user_id, ledger_id, fingerprint, out_restored) !=
        0) {
        set_res(out_res, 500, "恢复忽略失败");
        return -1;
    }
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_get_push_pref(void*                     pool,
                              int64_t                   user_id,
                              int64_t                   ledger_id,
                              csilk_json_t**            out_resp,
                              insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !out_resp) {
        set_res(out_res, 1002, "无效的参数");
        return -1;
    }
    mf_insight_push_pref_t pref;
    if (mf_insight_repo_get_push_pref(pool, user_id, ledger_id, &pref) != 0) {
        set_res(out_res, 500, "读取推送偏好失败");
        return -1;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_bool(resp, "enabled", pref.enabled);
    csilk_json_add_string(resp, "min_severity", mf_insight_severity_str(pref.min_severity));
    csilk_json_add_string(resp, "last_push_date", pref.last_push_date);
    *out_resp = resp;
    set_res(out_res, 0, "ok");
    return 0;
}

int
insight_usecase_set_push_pref(void*                     pool,
                              int64_t                   user_id,
                              int64_t                   ledger_id,
                              bool                      enabled,
                              mf_insight_severity_t     min_severity,
                              insight_usecase_result_t* out_res)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 ||
        (min_severity != MF_INSIGHT_SEV_WARNING && min_severity != MF_INSIGHT_SEV_CRITICAL)) {
        set_res(out_res, 1002, "min_severity 仅允许 warning 或 critical");
        return -1;
    }
    if (mf_insight_repo_upsert_push_pref(pool, user_id, ledger_id, enabled, min_severity) != 0) {
        set_res(out_res, 500, "更新推送偏好失败");
        return -1;
    }
    set_res(out_res, 0, "ok");
    return 0;
}

static size_t
build_digest_message(const csilk_json_t*   eval_resp,
                     mf_insight_severity_t min_severity,
                     const char*           header,
                     char*                 out_body,
                     size_t                body_cap,
                     char*                 out_fp_hash,
                     size_t                hash_cap)
{
    csilk_json_t* items = csilk_json_get(eval_resp, "items");
    size_t        item_n = items ? csilk_json_array_size(items) : 0;
    const char*   matched_fps[MF_INSIGHT_MAX_RETURNED];
    size_t        matched_n = 0;
    size_t        off = 0;
    int           n_written = snprintf(out_body, body_cap, "%s\n", header);
    if (n_written > 0) {
        off = (size_t)n_written < body_cap ? (size_t)n_written : body_cap - 1;
    }

    for (size_t j = 0; j < item_n && matched_n < MF_INSIGHT_MAX_RETURNED; j++) {
        csilk_json_t*         it = csilk_json_array_get(items, j);
        const char*           sev_s = csilk_json_get_string(it, "severity");
        mf_insight_severity_t sev = mf_insight_parse_severity(sev_s);
        if (sev < min_severity) {
            continue;
        }
        const char* fp = csilk_json_get_string(it, "fingerprint");
        const char* title = csilk_json_get_string(it, "title");
        const char* sum = csilk_json_get_string(it, "summary");
        matched_fps[matched_n++] = fp;
        if (off < body_cap - 1) {
            int add = snprintf(out_body + off,
                               body_cap - off,
                               "• [%s] %s：%s\n",
                               sev == MF_INSIGHT_SEV_CRITICAL ? "严重" : "预警",
                               title ? title : "",
                               sum ? sum : "");
            if (add > 0) {
                off += (size_t)add;
                if (off >= body_cap) {
                    off = body_cap - 1;
                }
            }
        }
    }

    if (matched_n > 0) {
        mf_insight_hash_fingerprints(matched_fps, matched_n, out_fp_hash, hash_cap);
    }
    return matched_n;
}

static int
default_realtime_enqueue_fn(
    void* pool, int64_t user_id, const char* title, const char* content, void* udata)
{
    (void)udata;
    int64_t push_id = 0;
    char    err[256] = {0};
    return im_push_usecase_enqueue(
        pool, user_id, 0, "scheduler", title, content, 1800, &push_id, err, sizeof(err));
}

int
insight_usecase_run_daily_digest(void* pool, insight_push_enqueue_fn enqueue_fn, void* udata)
{
    if (!pool || !enqueue_fn) {
        return -1;
    }
    mf_insight_push_pref_t* prefs = NULL;
    size_t                  pref_n = 0;
    if (mf_insight_repo_list_enabled_push_prefs(pool, &prefs, &pref_n) != 0 || pref_n == 0) {
        free(prefs);
        return 0;
    }

    char today_ymd[16];
    format_date_offset(time(NULL), 0, today_ymd, sizeof(today_ymd));

    for (size_t i = 0; i < pref_n; i++) {
        const mf_insight_push_pref_t* p = &prefs[i];
        char                          role[32] = {0};
        if (!ledger_get_user_role(
                (csilk_db_pool_t*)pool, p->ledger_id, p->user_id, role, sizeof(role))) {
            continue;
        }
        if (strcmp(p->last_push_date, today_ymd) == 0) {
            continue;
        }

        csilk_json_t*            eval_resp = NULL;
        insight_usecase_result_t res = {0};
        if (insight_usecase_evaluate(pool, p->user_id, p->ledger_id, &eval_resp, &res) != 0 ||
            !eval_resp) {
            continue;
        }

        char   body[1800];
        char   fp_hash[32] = {0};
        size_t matched_n = build_digest_message(eval_resp,
                                                p->min_severity,
                                                "今日检测到以下高优财务提醒：",
                                                body,
                                                sizeof(body),
                                                fp_hash,
                                                sizeof(fp_hash));

        if (matched_n > 0) {
            bool same_fp = (strcmp(fp_hash, p->last_fingerprints_hash) == 0);
            int  age_days =
                p->last_push_date[0] ? days_between_dates(p->last_push_date, today_ymd) : 9999;
            if (!same_fp || age_days >= 3) {
                if (enqueue_fn(pool, p->user_id, "【Minefolio 财务预警汇总】", body, udata) == 0) {
                    mf_insight_repo_mark_pushed(pool, p->user_id, p->ledger_id, today_ymd, fp_hash);
                }
            }
        }
        csilk_json_free(eval_resp);
    }

    free(prefs);
    return 0;
}

int
insight_usecase_notify_realtime(void*                   pool,
                                int64_t                 user_id,
                                int64_t                 ledger_id,
                                insight_push_enqueue_fn enqueue_fn,
                                void*                   udata)
{
    if (!pool || user_id <= 0 || ledger_id <= 0) {
        return -1;
    }

    mf_insight_push_pref_t pref;
    if (mf_insight_repo_get_push_pref(pool, user_id, ledger_id, &pref) != 0 || !pref.enabled) {
        return 0;
    }

    csilk_json_t*            eval_resp = NULL;
    insight_usecase_result_t res = {0};
    if (insight_usecase_evaluate(pool, user_id, ledger_id, &eval_resp, &res) != 0 || !eval_resp) {
        return -1;
    }

    char   body[1800];
    char   fp_hash[32] = {0};
    size_t matched_n = build_digest_message(eval_resp,
                                            pref.min_severity,
                                            "检测到新的高优财务异动：",
                                            body,
                                            sizeof(body),
                                            fp_hash,
                                            sizeof(fp_hash));
    if (matched_n > 0 && strcmp(fp_hash, pref.last_fingerprints_hash) != 0) {
        insight_push_enqueue_fn eff_enqueue =
            enqueue_fn ? enqueue_fn : default_realtime_enqueue_fn;
        if (eff_enqueue(pool, user_id, "【Minefolio 实时财务预警】", body, udata) == 0) {
            char today_ymd[16];
            format_date_offset(time(NULL), 0, today_ymd, sizeof(today_ymd));
            mf_insight_repo_mark_pushed(pool, user_id, ledger_id, today_ymd, fp_hash);
        }
    }

    csilk_json_free(eval_resp);
    return 0;
}
