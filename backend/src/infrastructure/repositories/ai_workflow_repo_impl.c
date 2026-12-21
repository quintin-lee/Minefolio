/**
 * @file ai_workflow_repo_impl.c
 * @brief AI 工作流预采集与指标聚合仓储实现 (Infrastructure Layer)
 */

#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <string.h>

static int
clamp_limit(int limit, int min_val, int max_val, int def_val)
{
    if (limit <= 0) {
        return def_val;
    }
    if (limit < min_val) {
        return min_val;
    }
    if (limit > max_val) {
        return max_val;
    }
    return limit;
}

double
mf_ai_repo_avg_monthly_burn_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return 0.0;
    }
    char          lid_str[32];
    csilk_json_t* res = NULL;
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        const csilk_db_param_t params[] = {db_param_text(lid_str),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT AVG(monthly_sum) as avg_burn FROM ("
            "  SELECT SUM(de.amount) as monthly_sum FROM daily_expenses de "
            "  LEFT JOIN assets _ra ON de.asset_id = _ra.id "
            "  WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                "de") " AND de.expense_type = 'expense' "
                      "  AND " MF_RBAC_ASSET_UNMASKED_SQL(
                          "_ra") " "
                                 "  GROUP BY substr(CAST(de.expense_date AS TEXT), 1, 7)"
                                 ") sub",
            params);
    } else {
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT AVG(monthly_sum) as avg_burn FROM ("
            "  SELECT SUM(de.amount) as monthly_sum FROM daily_expenses de "
            "  LEFT JOIN assets _ra ON de.asset_id = _ra.id "
            "  WHERE de.user_id = ? AND de.expense_type = 'expense' "
            "  AND " MF_RBAC_ASSET_UNMASKED_SQL(
                "_ra") " "
                       "  GROUP BY substr(CAST(de.expense_date AS TEXT), 1, 7)"
                       ") sub",
            params);
    }
    double avg_burn = 0.0;
    if (res && csilk_json_is_array(res) && csilk_json_array_size(res) > 0) {
        avg_burn = db_get_num(csilk_json_array_get(res, 0), "avg_burn");
    }
    if (res) {
        csilk_json_free(res);
    }
    return avg_burn;
}

double
mf_ai_repo_avg_monthly_burn(csilk_db_pool_t* pool, int64_t user_id)
{
    return mf_ai_repo_avg_monthly_burn_ledger(pool, user_id, 0);
}

double
mf_ai_repo_avg_monthly_income_ledger(csilk_db_pool_t* pool,
                                     int64_t          user_id,
                                     int64_t          ledger_id,
                                     bool             positive_only)
{
    if (!pool || user_id <= 0) {
        return 0.0;
    }
    char          lid_str[32];
    csilk_json_t* rows = NULL;
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        const csilk_db_param_t params[] = {db_param_text(lid_str),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()};
        const char*            sql =
            positive_only
                           ? "SELECT AVG(mv) as avg_income FROM ("
                             "  SELECT substr(CAST(de.expense_date AS TEXT),1,7) as ym, SUM(de.amount) as mv "
                             "  FROM daily_expenses de LEFT JOIN assets _ra ON de.asset_id = _ra.id "
                             "  WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                      "de") " AND de.expense_type='income' "
                                       "  AND de.amount>0 AND " MF_RBAC_ASSET_UNMASKED_SQL(
                                "_ra") " GROUP BY ym"
                                                  ") t"
                           : "SELECT AVG(monthly_sum) as avg_income FROM ("
                             "  SELECT SUM(de.amount) as monthly_sum FROM daily_expenses de "
                             "  LEFT JOIN assets _ra ON de.asset_id = _ra.id "
                             "  WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                      "de") " AND de.expense_type = 'income' "
                                       "  AND " MF_RBAC_ASSET_UNMASKED_SQL(
                                "_ra") " "
                                                  "  GROUP BY substr(CAST(de.expense_date AS TEXT),1,7)) sub";
        rows = csilk_db_query_param_json_typed(pool, sql, params);
    } else {
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()};
        const char*            sql =
            positive_only
                           ? "SELECT AVG(mv) as avg_income FROM ("
                             "  SELECT substr(CAST(de.expense_date AS TEXT),1,7) as ym, SUM(de.amount) as mv "
                             "  FROM daily_expenses de LEFT JOIN assets _ra ON de.asset_id = _ra.id "
                             "  WHERE de.user_id=? AND de.expense_type='income' AND de.amount>0 "
                             "  AND " MF_RBAC_ASSET_UNMASKED_SQL("_ra") " "
                                                                        "  GROUP BY ym"
                                                                        ") t"
                           : "SELECT AVG(monthly_sum) as avg_income FROM ("
                             "  SELECT SUM(de.amount) as monthly_sum FROM daily_expenses de "
                             "  LEFT JOIN assets _ra ON de.asset_id = _ra.id "
                             "  WHERE de.user_id = ? AND de.expense_type = 'income' "
                             "  AND " MF_RBAC_ASSET_UNMASKED_SQL(
                      "_ra") " "
                                        "  GROUP BY substr(CAST(de.expense_date AS TEXT),1,7)) sub";
        rows = csilk_db_query_param_json_typed(pool, sql, params);
    }
    double avg_income = 0.0;
    if (rows && csilk_json_is_array(rows) && csilk_json_array_size(rows) > 0) {
        avg_income = db_get_num(csilk_json_array_get(rows, 0), "avg_income");
    }
    if (rows) {
        csilk_json_free(rows);
    }
    return avg_income;
}

double
mf_ai_repo_avg_monthly_income(csilk_db_pool_t* pool, int64_t user_id, bool positive_only)
{
    return mf_ai_repo_avg_monthly_income_ledger(pool, user_id, 0, positive_only);
}

csilk_json_t*
mf_ai_repo_expenses_since_ledger(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* since_date, int limit)
{
    if (!pool || user_id <= 0 || !since_date || !since_date[0]) {
        return NULL;
    }
    int  lim = clamp_limit(limit, 1, 2000, 500);
    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    char sql[1280];
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        snprintf(sql,
                 sizeof(sql),
                 "SELECT de.id, de.amount, de.expense_date, de.note, "
                 "COALESCE(c.name,'未分类') as category_name, de.category_id "
                 "FROM daily_expenses de LEFT JOIN categories c ON c.id=de.category_id "
                 "LEFT JOIN assets _ra ON de.asset_id=_ra.id "
                 "WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                     "de") " AND de.expense_type='expense' "
                           "AND de.expense_date >= ? AND " MF_RBAC_ASSET_UNMASKED_SQL(
                               "_ra") " "
                                      "ORDER BY de.expense_date DESC, de.id DESC LIMIT %d",
                 lim);
        const char* params[] = {
            lid_str, uid_str, uid_str, uid_str, since_date, uid_str, uid_str, NULL};
        return csilk_db_query_param_json(pool, sql, params);
    }
    snprintf(sql,
             sizeof(sql),
             "SELECT de.id, de.amount, de.expense_date, de.note, "
             "COALESCE(c.name,'未分类') as category_name, de.category_id "
             "FROM daily_expenses de LEFT JOIN categories c ON c.id=de.category_id "
             "LEFT JOIN assets _ra ON de.asset_id=_ra.id "
             "WHERE de.user_id=? AND de.expense_type='expense' AND de.expense_date >= ? "
             "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                 "_ra") " "
                        "ORDER BY de.expense_date DESC, de.id DESC LIMIT %d",
             lim);
    const char* params[] = {uid_str, since_date, uid_str, uid_str, NULL};
    return csilk_db_query_param_json(pool, sql, params);
}

csilk_json_t*
mf_ai_repo_expenses_since(csilk_db_pool_t* pool, int64_t user_id, const char* since_date, int limit)
{
    return mf_ai_repo_expenses_since_ledger(pool, user_id, 0, since_date, limit);
}

csilk_json_t*
mf_ai_repo_expense_category_stats_since_ledger(csilk_db_pool_t* pool,
                                               int64_t          user_id,
                                               int64_t          ledger_id,
                                               const char*      since_date)
{
    if (!pool || user_id <= 0 || !since_date || !since_date[0]) {
        return NULL;
    }
    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        const char* params[] = {
            lid_str, uid_str, uid_str, uid_str, since_date, uid_str, uid_str, NULL};
        return csilk_db_query_param_json(
            pool,
            "SELECT de.category_id, COALESCE(c.name,'未分类') as category_name, "
            "COUNT(*) as cnt, AVG(de.amount) as avg_amt, "
            "AVG(de.amount*de.amount) as avg_sq "
            "FROM daily_expenses de LEFT JOIN categories c ON c.id=de.category_id "
            "LEFT JOIN assets _ra ON de.asset_id=_ra.id "
            "WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                "de") " AND de.expense_type='expense' "
                      "AND de.expense_date >= ? AND " MF_RBAC_ASSET_UNMASKED_SQL(
                          "_ra") " "
                                 "GROUP BY de.category_id, c.name",
            params);
    }
    const char* params[] = {uid_str, since_date, uid_str, uid_str, NULL};
    return csilk_db_query_param_json(
        pool,
        "SELECT de.category_id, COALESCE(c.name,'未分类') as category_name, "
        "COUNT(*) as cnt, AVG(de.amount) as avg_amt, "
        "AVG(de.amount*de.amount) as avg_sq "
        "FROM daily_expenses de LEFT JOIN categories c ON c.id=de.category_id "
        "LEFT JOIN assets _ra ON de.asset_id=_ra.id "
        "WHERE de.user_id=? AND de.expense_type='expense' AND de.expense_date >= ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("_ra") " GROUP BY de.category_id, c.name",
        params);
}

csilk_json_t*
mf_ai_repo_expense_category_stats_since(csilk_db_pool_t* pool,
                                        int64_t          user_id,
                                        const char*      since_date)
{
    return mf_ai_repo_expense_category_stats_since_ledger(pool, user_id, 0, since_date);
}

csilk_json_t*
mf_ai_repo_transactions_since_ledger(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* since_date, int limit)
{
    if (!pool || user_id <= 0 || !since_date || !since_date[0]) {
        return NULL;
    }
    int  lim = clamp_limit(limit, 1, 2000, 500);
    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    char sql[1280];
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        snprintf(sql,
                 sizeof(sql),
                 "SELECT t.id, t.amount, t.transaction_type, t.note, t.transaction_date "
                 "FROM transactions t LEFT JOIN assets _ra ON t.asset_id=_ra.id "
                 "WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                     "t") " AND t.transaction_date >= ? "
                          "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                              "_ra") " "
                                     "ORDER BY t.transaction_date DESC LIMIT %d",
                 lim);
        const char* params[] = {
            lid_str, uid_str, uid_str, uid_str, since_date, uid_str, uid_str, NULL};
        return csilk_db_query_param_json(pool, sql, params);
    }
    snprintf(sql,
             sizeof(sql),
             "SELECT t.id, t.amount, t.transaction_type, t.note, t.transaction_date "
             "FROM transactions t LEFT JOIN assets _ra ON t.asset_id=_ra.id "
             "WHERE t.user_id=? AND t.transaction_date >= ? AND " MF_RBAC_ASSET_UNMASKED_SQL(
                 "_ra") " ORDER BY t.transaction_date DESC LIMIT %d",
             lim);
    const char* params[] = {uid_str, since_date, uid_str, uid_str, NULL};
    return csilk_db_query_param_json(pool, sql, params);
}

csilk_json_t*
mf_ai_repo_transactions_since(csilk_db_pool_t* pool,
                              int64_t          user_id,
                              const char*      since_date,
                              int              limit)
{
    return mf_ai_repo_transactions_since_ledger(pool, user_id, 0, since_date, limit);
}

csilk_json_t*
mf_ai_repo_active_cashflow_schedules_ledger(csilk_db_pool_t* pool,
                                            int64_t          user_id,
                                            int64_t          ledger_id)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        const char* params[] = {
            lid_str, uid_str, uid_str, uid_str, uid_str, uid_str, uid_str, uid_str, NULL};
        return csilk_db_query_param_json(
            pool,
            "SELECT cs.id, cs.name, cs.expected_amount, cs.flow_type, cs.start_date, cs.note "
            "FROM cashflow_schedules cs "
            "LEFT JOIN assets sa ON cs.source_asset_id = sa.id "
            "LEFT JOIN assets ta ON cs.target_asset_id = ta.id "
            "WHERE " MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL(
                "cs", "sa") " AND cs.status='active' "
                            "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                                "sa") " "
                                      "AND " MF_RBAC_ASSET_UNMASKED_SQL("ta"),
            params);
    }
    const char* params[] = {uid_str, uid_str, uid_str, uid_str, uid_str, NULL};
    return csilk_db_query_param_json(
        pool,
        "SELECT cs.id, cs.name, cs.expected_amount, cs.flow_type, cs.start_date, cs.note "
        "FROM cashflow_schedules cs "
        "LEFT JOIN assets sa ON cs.source_asset_id = sa.id "
        "LEFT JOIN assets ta ON cs.target_asset_id = ta.id "
        "WHERE cs.user_id=? AND cs.status='active' "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("sa") " "
                                                "AND " MF_RBAC_ASSET_UNMASKED_SQL("ta"),
        params);
}

csilk_json_t*
mf_ai_repo_active_cashflow_schedules(csilk_db_pool_t* pool, int64_t user_id)
{
    return mf_ai_repo_active_cashflow_schedules_ledger(pool, user_id, 0);
}

csilk_json_t*
mf_ai_repo_recurring_expenses_since_ledger(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* since_date, int limit)
{
    if (!pool || user_id <= 0 || !since_date || !since_date[0]) {
        return NULL;
    }
    int  lim = clamp_limit(limit, 1, 200, 50);
    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    char sql[1792];
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        snprintf(sql,
                 sizeof(sql),
                 "SELECT de.category_id, COALESCE(c.name,'') as category_name, "
                 "de.amount, COUNT(*) as cnt, MIN(de.expense_date) as first_date, "
                 "MAX(de.expense_date) as last_date, %s as notes "
                 "FROM daily_expenses de LEFT JOIN categories c ON c.id=de.category_id "
                 "LEFT JOIN assets _ra ON de.asset_id=_ra.id "
                 "WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                     "de") " AND de.expense_type='expense' "
                           "AND de.expense_date >= ? AND " MF_RBAC_ASSET_UNMASKED_SQL(
                               "_ra") " "
                                      "GROUP BY de.category_id, c.name, de.amount "
                                      "HAVING COUNT(*) >= 2 ORDER BY cnt DESC LIMIT %d",
                 db_is_postgres() ? "STRING_AGG(de.note, ' | ')" : "GROUP_CONCAT(de.note, ' | ')",
                 lim);
        const char* params[] = {
            lid_str, uid_str, uid_str, uid_str, since_date, uid_str, uid_str, NULL};
        return csilk_db_query_param_json(pool, sql, params);
    }
    snprintf(
        sql,
        sizeof(sql),
        "SELECT de.category_id, COALESCE(c.name,'') as category_name, "
        "de.amount, COUNT(*) as cnt, MIN(de.expense_date) as first_date, "
        "MAX(de.expense_date) as last_date, %s as notes "
        "FROM daily_expenses de LEFT JOIN categories c ON c.id=de.category_id "
        "LEFT JOIN assets _ra ON de.asset_id=_ra.id "
        "WHERE de.user_id=? AND de.expense_type='expense' AND de.expense_date >= ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("_ra") " "
                                                 "GROUP BY de.category_id, c.name, de.amount "
                                                 "HAVING COUNT(*) >= 2 ORDER BY cnt DESC LIMIT %d",
        db_is_postgres() ? "STRING_AGG(de.note, ' | ')" : "GROUP_CONCAT(de.note, ' | ')",
        lim);
    const char* params[] = {uid_str, since_date, uid_str, uid_str, NULL};
    return csilk_db_query_param_json(pool, sql, params);
}

csilk_json_t*
mf_ai_repo_recurring_expenses_since(csilk_db_pool_t* pool,
                                    int64_t          user_id,
                                    const char*      since_date,
                                    int              limit)
{
    return mf_ai_repo_recurring_expenses_since_ledger(pool, user_id, 0, since_date, limit);
}

double
mf_ai_repo_monthly_income_expenses_total_ledger(csilk_db_pool_t* pool,
                                                int64_t          user_id,
                                                int64_t          ledger_id,
                                                const char*      month_pattern)
{
    if (!pool || user_id <= 0 || !month_pattern || !month_pattern[0]) {
        return 0.0;
    }
    char          lid_str[32];
    csilk_json_t* res = NULL;
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        const csilk_db_param_t params[] = {db_param_text(lid_str),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_text(month_pattern),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT COALESCE(SUM(de.amount),0) as total FROM daily_expenses de "
            "LEFT JOIN assets _ra ON de.asset_id = _ra.id "
            "WHERE " MF_LEDGER_SHARED_ACCESS_SQL(
                "de") " AND de.expense_type='income' "
                      "AND CAST(de.expense_date AS TEXT) LIKE ? AND " MF_RBAC_ASSET_UNMASKED_SQL(
                          "_ra"),
            params);
    } else {
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_text(month_pattern),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT COALESCE(SUM(de.amount),0) as total FROM daily_expenses de "
            "LEFT JOIN assets _ra ON de.asset_id = _ra.id "
            "WHERE de.user_id=? AND de.expense_type='income' "
            "AND CAST(de.expense_date AS TEXT) LIKE ? AND " MF_RBAC_ASSET_UNMASKED_SQL("_ra"),
            params);
    }
    double total = 0.0;
    if (res && csilk_json_is_array(res) && csilk_json_array_size(res) > 0) {
        total = db_get_num(csilk_json_array_get(res, 0), "total");
    }
    if (res) {
        csilk_json_free(res);
    }
    return total;
}

double
mf_ai_repo_monthly_income_expenses_total(csilk_db_pool_t* pool,
                                         int64_t          user_id,
                                         const char*      month_pattern)
{
    return mf_ai_repo_monthly_income_expenses_total_ledger(pool, user_id, 0, month_pattern);
}

int
mf_ai_repo_monthly_tx_inflows_ledger(csilk_db_pool_t* pool,
                                     int64_t          user_id,
                                     int64_t          ledger_id,
                                     const char*      month_pattern,
                                     double*          out_total,
                                     int64_t*         out_count)
{
    if (out_total) {
        *out_total = 0.0;
    }
    if (out_count) {
        *out_count = 0;
    }
    if (!pool || user_id <= 0 || !month_pattern || !month_pattern[0]) {
        return -1;
    }
    char          lid_str[32];
    csilk_json_t* res_tx = NULL;
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        const csilk_db_param_t params[] = {db_param_text(lid_str),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_text(month_pattern),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()};
        res_tx = csilk_db_query_param_json_typed(
            pool,
            "SELECT COALESCE(SUM(t.amount),0) as total, COUNT(*) as cnt "
            "FROM transactions t LEFT JOIN assets _ra ON t.asset_id = _ra.id "
            "WHERE " MF_LEDGER_SHARED_ACCESS_SQL("t") " AND t.transaction_type IN "
                                                      "('income','deposit','transfer_in') AND "
                                                      "CAST(t.transaction_date AS TEXT) LIKE ? "
                                                      "AND " MF_RBAC_ASSET_UNMASKED_SQL("_ra"),
            params);
    } else {
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_text(month_pattern),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()};
        res_tx = csilk_db_query_param_json_typed(
            pool,
            "SELECT COALESCE(SUM(t.amount),0) as total, COUNT(*) as cnt "
            "FROM transactions t LEFT JOIN assets _ra ON t.asset_id = _ra.id "
            "WHERE t.user_id=? AND t.transaction_type IN "
            "('income','deposit','transfer_in') AND CAST(t.transaction_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("_ra"),
            params);
    }
    if (!res_tx) {
        return -1;
    }
    if (csilk_json_is_array(res_tx) && csilk_json_array_size(res_tx) > 0) {
        const csilk_json_t* row = csilk_json_array_get(res_tx, 0);
        if (out_total) {
            *out_total = db_get_num(row, "total");
        }
        if (out_count) {
            *out_count = db_get_int(row, "cnt");
        }
    }
    csilk_json_free(res_tx);
    return 0;
}

int
mf_ai_repo_monthly_tx_inflows(csilk_db_pool_t* pool,
                              int64_t          user_id,
                              const char*      month_pattern,
                              double*          out_total,
                              int64_t*         out_count)
{
    return mf_ai_repo_monthly_tx_inflows_ledger(
        pool, user_id, 0, month_pattern, out_total, out_count);
}

bool
mf_ai_repo_exchange_rate_lookup(csilk_db_pool_t* pool,
                                const char*      base,
                                const char*      target,
                                double*          out_rate)
{
    if (!pool || !base || !base[0] || !target || !target[0] || !out_rate) {
        return false;
    }
    const char*   p[] = {base, target, NULL};
    csilk_json_t* q = csilk_db_query_param_json(
        pool,
        "SELECT rate FROM exchange_rates WHERE base_currency=? AND target_currency=? "
        "ORDER BY id DESC LIMIT 1",
        p);
    if (q && csilk_json_array_size(q) > 0) {
        double db_r = db_get_num(csilk_json_array_get(q, 0), "rate");
        if (db_r > 0.0) {
            *out_rate = db_r;
            csilk_json_free(q);
            return true;
        }
    }
    if (q) {
        csilk_json_free(q);
    }

    const char*   p_inv[] = {target, base, NULL};
    csilk_json_t* q_inv = csilk_db_query_param_json(
        pool,
        "SELECT rate FROM exchange_rates WHERE base_currency=? AND target_currency=? "
        "ORDER BY id DESC LIMIT 1",
        p_inv);
    if (q_inv && csilk_json_array_size(q_inv) > 0) {
        double inv_r = db_get_num(csilk_json_array_get(q_inv, 0), "rate");
        if (inv_r > 0.0) {
            *out_rate = 1.0 / inv_r;
            csilk_json_free(q_inv);
            return true;
        }
    }
    if (q_inv) {
        csilk_json_free(q_inv);
    }
    return false;
}

csilk_json_t*
mf_ai_repo_news_reports_query(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* date_str, int64_t days)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    if (date_str && date_str[0]) {
        if (ledger_id > 0) {
            return csilk_db_query_param_json_typed(
                pool,
                "SELECT report_date, title, analysis, status, error_msg, model_used, "
                "       created_at FROM ai_news_reports "
                "WHERE user_id=? AND ledger_id=? AND report_date=? LIMIT 1",
                (const csilk_db_param_t[]){db_param_i64(user_id),
                                           db_param_i64(ledger_id),
                                           db_param_text(date_str),
                                           csilk_db_params_end()});
        }
        return csilk_db_query_param_json_typed(
            pool,
            "SELECT report_date, title, analysis, status, error_msg, model_used, "
            "       created_at FROM ai_news_reports "
            "WHERE user_id=? AND report_date=? LIMIT 1",
            (const csilk_db_param_t[]){
                db_param_i64(user_id), db_param_text(date_str), csilk_db_params_end()});
    }

    int lim = clamp_limit((int)days, 1, 30, 1);
    if (ledger_id > 0) {
        return csilk_db_query_param_json_typed(
            pool,
            "SELECT report_date, title, analysis, status, error_msg, model_used, "
            "       created_at FROM ai_news_reports "
            "WHERE user_id=? AND ledger_id=? AND status IN ('done','error') "
            "ORDER BY report_date DESC LIMIT ?",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       db_param_i64(lim),
                                       csilk_db_params_end()});
    }
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT report_date, title, analysis, status, error_msg, model_used, "
        "       created_at FROM ai_news_reports "
        "WHERE user_id=? AND status IN ('done','error') "
        "ORDER BY report_date DESC LIMIT ?",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_i64(lim), csilk_db_params_end()});
}

csilk_json_t*
mf_ai_repo_monthly_cashflow_trend(csilk_db_pool_t* pool,
                                  int64_t          user_id,
                                  int64_t          ledger_id,
                                  int              limit)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    int  lim = clamp_limit(limit, 1, 24, 6);
    char uid_str[32], lid_str[32], lim_str[16];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(lim_str, sizeof(lim_str), "%d", lim);

    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        const char* p[] = {lid_str, uid_str, uid_str, uid_str, uid_str, uid_str, lim_str, NULL};
        return csilk_db_query_param_json(
            pool,
            "SELECT substr(CAST(de.expense_date AS TEXT), 1, 7) as month, "
            "       SUM(CASE WHEN de.expense_type='income' THEN de.amount ELSE 0 END) as income, "
            "       SUM(CASE WHEN de.expense_type='expense' THEN de.amount ELSE 0 END) as expense "
            "FROM daily_expenses de LEFT JOIN assets _ra ON de.asset_id = _ra.id "
            "WHERE " MF_LEDGER_SHARED_ACCESS_SQL("de") " AND " MF_RBAC_ASSET_UNMASKED_SQL(
                "_ra") " "
                       "GROUP BY substr(CAST(de.expense_date AS TEXT), 1, 7) "
                       "ORDER BY month DESC LIMIT ?",
            p);
    }
    const char* p[] = {uid_str, uid_str, uid_str, lim_str, NULL};
    return csilk_db_query_param_json(
        pool,
        "SELECT substr(CAST(de.expense_date AS TEXT), 1, 7) as month, "
        "       SUM(CASE WHEN de.expense_type='income' THEN de.amount ELSE 0 END) as income, "
        "       SUM(CASE WHEN de.expense_type='expense' THEN de.amount ELSE 0 END) as expense "
        "FROM daily_expenses de LEFT JOIN assets _ra ON de.asset_id = _ra.id "
        "WHERE de.user_id=? AND " MF_RBAC_ASSET_UNMASKED_SQL(
            "_ra") " "
                   "GROUP BY substr(CAST(de.expense_date AS TEXT), 1, 7) "
                   "ORDER BY month DESC LIMIT ?",
        p);
}
