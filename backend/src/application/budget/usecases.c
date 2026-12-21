#include "application/budget/usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/financial/decimal.h"
#include "domain/budget/rules.h"
#include "domain/category/repository.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "services/ai/memory/user_memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
set_res(budget_usecase_result_t* out_res, int code, const char* msg)
{
    if (!out_res) {
        return;
    }
    out_res->code = code;
    snprintf(out_res->message, sizeof(out_res->message), "%s", msg ? msg : "");
}

csilk_json_t*
budget_usecase_list(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    return mf_budget_repo_list(pool, user_id, ledger_id);
}

int
budget_usecase_upsert(csilk_db_pool_t*           pool,
                      const budget_upsert_cmd_t* cmd,
                      csilk_json_t**             out_saved,
                      budget_usecase_result_t*   out_res)
{
    if (out_saved) {
        *out_saved = NULL;
    }
    if (!pool || !cmd || cmd->user_id <= 0) {
        set_res(out_res, 1002, "参数错误");
        return -1;
    }
    if (cmd->category_id < 0) {
        set_res(out_res, 1002, "category_id 不能为负数");
        return -1;
    }

    decimal_t lim_d = decimal_zero();
    if (!cmd->monthly_limit_str[0] ||
        decimal_from_string(cmd->monthly_limit_str, &lim_d) != DECIMAL_OK ||
        !decimal_is_positive(lim_d)) {
        set_res(out_res, 1002, "monthly_limit 必须大于 0");
        return -1;
    }

    if (cmd->category_id > 0 &&
        mf_category_repo_exists(pool, cmd->user_id, cmd->ledger_id, cmd->category_id) <= 0) {
        set_res(out_res, 1003, "指定分类不存在");
        return -1;
    }

    char clean_note[256];
    ai_user_memory_sanitize_text(cmd->note ? cmd->note : "", clean_note, sizeof(clean_note));

    int64_t out_id = 0;
    if (mf_budget_repo_upsert_str(pool,
                                  cmd->user_id,
                                  cmd->ledger_id,
                                  cmd->category_id,
                                  cmd->monthly_limit_str,
                                  cmd->alert_threshold_pct_str,
                                  clean_note,
                                  &out_id) != 0 ||
        out_id <= 0) {
        set_res(out_res, 500, "保存预算失败");
        return -1;
    }

    if (out_saved) {
        *out_saved = mf_budget_repo_get_by_id(pool, cmd->user_id, out_id);
    }
    set_res(out_res, 0, "ok");
    return 0;
}

int
budget_usecase_delete(csilk_db_pool_t*           pool,
                      const budget_delete_cmd_t* cmd,
                      budget_usecase_result_t*   out_res)
{
    if (!pool || !cmd || cmd->user_id <= 0 || cmd->budget_id <= 0) {
        set_res(out_res, 1002, "无效的预算 ID");
        return -1;
    }

    csilk_json_t* cur = mf_budget_repo_get_by_id(pool, cmd->user_id, cmd->budget_id);
    if (!cur) {
        set_res(out_res, 1003, "预算条目不存在或无权限");
        return -1;
    }
    int64_t b_lid = db_get_int(cur, "ledger_id");
    csilk_json_free(cur);

    if (b_lid > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(pool, b_lid, cmd->user_id, role, sizeof(role)) ||
            (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
            set_res(out_res, 1004, "Forbidden: editor permission required");
            return -1;
        }
    }

    if (mf_budget_repo_delete_by_id(pool, cmd->user_id, cmd->budget_id) != 0) {
        set_res(out_res, 1003, "预算条目不存在或无权限");
        return -1;
    }

    set_res(out_res, 0, "ok");
    return 0;
}

/* ── Budget Progress & Alert Check ── */

static void
get_today(char* buf, size_t cap)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(buf, cap, "%Y-%m-%d", &tm_now);
}

static decimal_t
query_period_expense(csilk_db_pool_t* pool,
                     int64_t          user_id,
                     int64_t          ledger_id,
                     int64_t          category_id,
                     const char*      period_start,
                     const char*      period_end)
{
    csilk_json_t* rows;
    if (category_id > 0) {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT COALESCE(SUM(ABS(amount)), '0') AS total FROM daily_expenses "
            "WHERE user_id = ? AND ledger_id = ? AND category_id = ? "
            "AND expense_type = 'expense' AND expense_date >= ? AND expense_date <= ?",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       db_param_i64(category_id),
                                       db_param_text(period_start),
                                       db_param_text(period_end),
                                       csilk_db_params_end()});
    } else {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT COALESCE(SUM(ABS(amount)), '0') AS total FROM daily_expenses "
            "WHERE user_id = ? AND ledger_id = ? AND expense_type = 'expense' "
            "AND expense_date >= ? AND expense_date <= ?",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       db_param_text(period_start),
                                       db_param_text(period_end),
                                       csilk_db_params_end()});
    }

    decimal_t total = decimal_zero();
    if (rows && csilk_json_array_size(rows) > 0) {
        const char* total_str = csilk_json_get_string(csilk_json_array_get(rows, 0), "total");
        if (total_str && total_str[0]) {
            decimal_from_string(total_str, &total);
        }
    }
    if (rows) {
        csilk_json_free(rows);
    }
    return total;
}

budget_check_result_t
budget_usecase_check_after_expense(csilk_db_pool_t* pool,
                                   int64_t          user_id,
                                   int64_t          ledger_id,
                                   int64_t          category_id,
                                   const char*      expense_date)
{
    budget_check_result_t result = {0};
    if (!pool || user_id <= 0) {
        return result;
    }

    char today[16];
    if (expense_date && expense_date[0]) {
        snprintf(today, sizeof(today), "%s", expense_date);
    } else {
        get_today(today, sizeof(today));
    }

    csilk_json_t* budgets = mf_budget_repo_list(pool, user_id, ledger_id);
    if (!budgets || !csilk_json_is_array(budgets)) {
        if (budgets) {
            csilk_json_free(budgets);
        }
        return result;
    }

    size_t n = csilk_json_array_size(budgets);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* b = csilk_json_array_get(budgets, i);
        int64_t       b_cat = db_get_int(b, "category_id");
        if (b_cat != 0 && b_cat != category_id) {
            continue;
        }

        const char*        period_str = csilk_json_get_string(b, "period");
        mf_budget_period_t period = MF_BUDGET_MONTHLY;
        if (period_str && strcmp(period_str, "yearly") == 0) {
            period = MF_BUDGET_YEARLY;
        } else if (period_str && strcmp(period_str, "custom") == 0) {
            period = MF_BUDGET_CUSTOM;
        }

        const char* cs = csilk_json_get_string(b, "custom_start");
        const char* ce = csilk_json_get_string(b, "custom_end");

        char p_start[24] = {0}, p_end[24] = {0};
        mf_budget_rule_calc_period(period, cs, ce, today, p_start, p_end);

        const char* limit_str = csilk_json_get_string(b, "monthly_limit");
        decimal_t   limit = decimal_zero();
        if (limit_str) {
            decimal_from_string(limit_str, &limit);
        }
        if (!decimal_is_positive(limit)) {
            continue;
        }

        decimal_t spent = query_period_expense(pool, user_id, ledger_id, b_cat, p_start, p_end);

        double spent_pct = 0.0;
        if (decimal_is_positive(limit)) {
            double s = decimal_to_double(spent);
            double l = decimal_to_double(limit);
            if (l > 0.0) {
                spent_pct = (s / l) * 100.0;
            }
        }

        double threshold = db_get_num(b, "alert_threshold_pct");
        if (threshold <= 0.0) {
            threshold = 80.0;
        }

        if (spent_pct >= threshold) {
            result.alert_needed = 1;
            result.budget_id = db_get_int(b, "id");
            result.category_id = b_cat;
            result.spent_pct = spent_pct;

            if (spent_pct > 100.0) {
                snprintf(result.alert_severity, sizeof(result.alert_severity), "error");
                snprintf(result.alert_title, sizeof(result.alert_title), "预算超支");
                snprintf(result.alert_content,
                         sizeof(result.alert_content),
                         "支出已达预算 %.0f%%，超出限额",
                         spent_pct);
            } else {
                snprintf(result.alert_severity, sizeof(result.alert_severity), "warning");
                snprintf(result.alert_title, sizeof(result.alert_title), "预算预警");
                snprintf(result.alert_content,
                         sizeof(result.alert_content),
                         "支出已达预算 %.0f%%，请注意控制",
                         spent_pct);
            }
            break;
        }
    }

    csilk_json_free(budgets);
    return result;
}

int
budget_usecase_refresh_snapshot(csilk_db_pool_t* pool,
                                int64_t          user_id,
                                int64_t          budget_id,
                                const char*      today)
{
    (void)pool;
    (void)user_id;
    (void)budget_id;
    (void)today;
    return 0;
}
