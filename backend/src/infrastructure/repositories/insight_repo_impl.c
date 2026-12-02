#include "infrastructure/repositories/insight_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
copy_str(char* dst, size_t cap, const char* src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

static void
fmt_i64(int64_t val, char out[static 32])
{
    snprintf(out, 32, "%lld", (long long)val);
}

int
mf_insight_repo_purge_expired_dismissals(void*       pool,
                                         int64_t     user_id,
                                         int64_t     ledger_id,
                                         const char* today_str)
{
    if (!pool || user_id <= 0 || !today_str) {
        return -1;
    }
    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "DELETE FROM ai_insight_dismissals "
        "WHERE user_id = ? AND ledger_id = ? AND snooze_until < ? AND snooze_until != '9999-12-31'",
        (const char*[]){uid_s, lid_s, today_str, NULL});
}

int
mf_insight_repo_is_dismissed(void*       pool,
                             int64_t     user_id,
                             int64_t     ledger_id,
                             const char* fingerprint,
                             const char* today_str,
                             bool*       out_dismissed)
{
    if (!pool || user_id <= 0 || !fingerprint || !today_str || !out_dismissed) {
        return -1;
    }
    *out_dismissed = false;
    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT 1 AS hit FROM ai_insight_dismissals "
        "WHERE user_id = ? AND ledger_id = ? AND fingerprint = ? AND snooze_until >= ? LIMIT 1",
        (const char*[]){uid_s, lid_s, fingerprint, today_str, NULL});
    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) > 0) {
        *out_dismissed = true;
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_upsert_dismissal(void*       pool,
                                 int64_t     user_id,
                                 int64_t     ledger_id,
                                 const char* fingerprint,
                                 const char* snooze_until)
{
    if (!pool || user_id <= 0 || !fingerprint || !snooze_until) {
        return -1;
    }
    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "INSERT INTO ai_insight_dismissals (user_id, ledger_id, fingerprint, snooze_until) "
        "VALUES (?, ?, ?, ?) "
        "ON CONFLICT(user_id, ledger_id, fingerprint) DO UPDATE SET "
        "snooze_until = excluded.snooze_until",
        (const char*[]){uid_s, lid_s, fingerprint, snooze_until, NULL});
}

int
mf_insight_repo_delete_dismissals(void*       pool,
                                  int64_t     user_id,
                                  int64_t     ledger_id,
                                  const char* fingerprint,
                                  int64_t*    out_deleted)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    int64_t before_cnt = 0;
    {
        csilk_json_t* r = csilk_db_query_param_json(
            db,
            "SELECT COUNT(*) AS cnt FROM ai_insight_dismissals WHERE user_id = ? AND ledger_id = ?",
            (const char*[]){uid_s, lid_s, NULL});
        if (r) {
            if (csilk_json_array_size(r) > 0) {
                before_cnt = db_get_int(csilk_json_array_get(r, 0), "cnt");
            }
            csilk_json_free(r);
        }
    }

    int rc = 0;
    if (fingerprint && fingerprint[0]) {
        rc = csilk_db_exec_param(
            db,
            "DELETE FROM ai_insight_dismissals WHERE user_id = ? AND ledger_id = ? AND fingerprint = ?",
            (const char*[]){uid_s, lid_s, fingerprint, NULL});
    } else {
        rc = csilk_db_exec_param(
            db,
            "DELETE FROM ai_insight_dismissals WHERE user_id = ? AND ledger_id = ?",
            (const char*[]){uid_s, lid_s, NULL});
    }
    if (rc != 0) {
        return -1;
    }

    if (out_deleted) {
        int64_t       after_cnt = 0;
        csilk_json_t* r = csilk_db_query_param_json(
            db,
            "SELECT COUNT(*) AS cnt FROM ai_insight_dismissals WHERE user_id = ? AND ledger_id = ?",
            (const char*[]){uid_s, lid_s, NULL});
        if (r) {
            if (csilk_json_array_size(r) > 0) {
                after_cnt = db_get_int(csilk_json_array_get(r, 0), "cnt");
            }
            csilk_json_free(r);
        }
        *out_deleted = before_cnt > after_cnt ? (before_cnt - after_cnt) : 0;
    }
    return 0;
}

int
mf_insight_repo_get_push_pref(void*                   pool,
                              int64_t                 user_id,
                              int64_t                 ledger_id,
                              mf_insight_push_pref_t* out_pref)
{
    if (!pool || user_id <= 0 || !out_pref) {
        return -1;
    }
    memset(out_pref, 0, sizeof(*out_pref));
    out_pref->user_id = user_id;
    out_pref->ledger_id = ledger_id;
    out_pref->enabled = false;
    out_pref->min_severity = MF_INSIGHT_SEV_WARNING;

    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT enabled, min_severity, last_push_date, last_fingerprints_hash "
        "FROM ai_insight_push_prefs WHERE user_id = ? AND ledger_id = ?",
        (const char*[]){uid_s, lid_s, NULL});
    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) > 0) {
        csilk_json_t* r = csilk_json_array_get(rows, 0);
        out_pref->enabled = db_get_int(r, "enabled") != 0;
        const char* sev = csilk_json_get_string(r, "min_severity");
        out_pref->min_severity = (sev && strcmp(sev, "critical") == 0)
                                     ? MF_INSIGHT_SEV_CRITICAL
                                     : MF_INSIGHT_SEV_WARNING;
        copy_str(out_pref->last_push_date,
                 sizeof(out_pref->last_push_date),
                 csilk_json_get_string(r, "last_push_date"));
        copy_str(out_pref->last_fingerprints_hash,
                 sizeof(out_pref->last_fingerprints_hash),
                 csilk_json_get_string(r, "last_fingerprints_hash"));
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_upsert_push_pref(void*                 pool,
                                 int64_t               user_id,
                                 int64_t               ledger_id,
                                 bool                  enabled,
                                 mf_insight_severity_t min_severity)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    const char* en_str = enabled ? "1" : "0";
    const char* sev_str = (min_severity == MF_INSIGHT_SEV_CRITICAL) ? "critical" : "warning";
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "INSERT INTO ai_insight_push_prefs (user_id, ledger_id, enabled, min_severity) "
        "VALUES (?, ?, ?, ?) "
        "ON CONFLICT(user_id, ledger_id) DO UPDATE SET "
        "enabled = excluded.enabled, min_severity = excluded.min_severity, "
        "updated_at = CURRENT_TIMESTAMP",
        (const char*[]){uid_s, lid_s, en_str, sev_str, NULL});
}

int
mf_insight_repo_list_enabled_push_prefs(void*                    pool,
                                        mf_insight_push_pref_t** out_list,
                                        size_t*                  out_count)
{
    if (!pool || !out_list || !out_count) {
        return -1;
    }
    *out_list = NULL;
    *out_count = 0;
    csilk_json_t* rows = csilk_db_query_json(
        (csilk_db_pool_t*)pool,
        "SELECT user_id, ledger_id, enabled, min_severity, last_push_date, last_fingerprints_hash "
        "FROM ai_insight_push_prefs WHERE enabled = 1");
    if (!rows) {
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n > 0) {
        mf_insight_push_pref_t* arr = calloc(n, sizeof(mf_insight_push_pref_t));
        if (!arr) {
            csilk_json_free(rows);
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(rows, i);
            arr[i].user_id = db_get_int(r, "user_id");
            arr[i].ledger_id = db_get_int(r, "ledger_id");
            arr[i].enabled = true;
            const char* sev = csilk_json_get_string(r, "min_severity");
            arr[i].min_severity = (sev && strcmp(sev, "critical") == 0)
                                      ? MF_INSIGHT_SEV_CRITICAL
                                      : MF_INSIGHT_SEV_WARNING;
            copy_str(arr[i].last_push_date,
                     sizeof(arr[i].last_push_date),
                     csilk_json_get_string(r, "last_push_date"));
            copy_str(arr[i].last_fingerprints_hash,
                     sizeof(arr[i].last_fingerprints_hash),
                     csilk_json_get_string(r, "last_fingerprints_hash"));
        }
        *out_list = arr;
        *out_count = n;
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_mark_pushed(void*       pool,
                            int64_t     user_id,
                            int64_t     ledger_id,
                            const char* push_date,
                            const char* fp_hash)
{
    if (!pool || user_id <= 0 || !push_date || !fp_hash) {
        return -1;
    }
    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "UPDATE ai_insight_push_prefs SET last_push_date = ?, last_fingerprints_hash = ?, "
        "updated_at = CURRENT_TIMESTAMP WHERE user_id = ? AND ledger_id = ?",
        (const char*[]){push_date, fp_hash, uid_s, lid_s, NULL});
}

int
mf_insight_repo_budget_stats(void*                         pool,
                             int64_t                       user_id,
                             int64_t                       ledger_id,
                             const char*                   cur_month_prefix,
                             const char*                   hist_start_date,
                             const char*                   cur_month_start,
                             double*                       out_cur_total,
                             double*                       out_hist_avg_total,
                             int*                          out_hist_months,
                             mf_insight_cat_budget_row_t** out_cats,
                             size_t*                       out_cat_count)
{
    if (!pool || user_id <= 0 || !cur_month_prefix || !hist_start_date || !cur_month_start) {
        return -1;
    }
    if (out_cur_total) *out_cur_total = 0.0;
    if (out_hist_avg_total) *out_hist_avg_total = 0.0;
    if (out_hist_months) *out_hist_months = 0;
    if (out_cats) *out_cats = NULL;
    if (out_cat_count) *out_cat_count = 0;

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             uid_s[32], lid_s[32], like_pat[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    snprintf(like_pat, sizeof(like_pat), "%s%%", cur_month_prefix);

    /* 1. Count distinct active historical months in [hist_start_date, cur_month_start) */
    int hist_months = 0;
    {
        csilk_json_t* rows = csilk_db_query_param_json(
            db,
            "SELECT SUBSTR(CAST(de.expense_date AS TEXT), 1, 7) AS ym, COALESCE(SUM(de.amount), 0) AS total "
            "FROM daily_expenses de "
            "LEFT JOIN assets a ON a.id = de.asset_id "
            "WHERE de.ledger_id = ? AND de.expense_type = 'expense' "
            "AND de.expense_date >= ? AND de.expense_date < ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
            "GROUP BY SUBSTR(CAST(de.expense_date AS TEXT), 1, 7)",
            (const char*[]){lid_s, hist_start_date, cur_month_start, uid_s, uid_s, NULL});
        if (!rows) {
            return -1;
        }
        size_t n = csilk_json_array_size(rows);
        double hist_sum = 0.0;
        for (size_t i = 0; i < n; i++) {
            double amt = db_get_num(csilk_json_array_get(rows, i), "total");
            if (amt > 0.0) {
                hist_sum += amt;
                hist_months++;
            }
        }
        csilk_json_free(rows);
        if (out_hist_months) *out_hist_months = hist_months;
        if (out_hist_avg_total && hist_months > 0) {
            *out_hist_avg_total = hist_sum / (double)hist_months;
        }
    }

    /* 2. Current month total */
    {
        csilk_json_t* rows = csilk_db_query_param_json(
            db,
            "SELECT COALESCE(SUM(de.amount), 0) AS total "
            "FROM daily_expenses de "
            "LEFT JOIN assets a ON a.id = de.asset_id "
            "WHERE de.ledger_id = ? AND de.expense_type = 'expense' "
            "AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
            (const char*[]){lid_s, like_pat, uid_s, uid_s, NULL});
        if (!rows) {
            return -1;
        }
        if (csilk_json_array_size(rows) > 0 && out_cur_total) {
            *out_cur_total = db_get_num(csilk_json_array_get(rows, 0), "total");
        }
        csilk_json_free(rows);
    }

    /* 3. Per-category current vs historical average */
    if (out_cats && out_cat_count) {
        csilk_json_t* rows = csilk_db_query_param_json(
            db,
            "SELECT de.category_id, COALESCE(c.name, '未分类') AS category_name, "
            "COALESCE(SUM(CASE WHEN CAST(de.expense_date AS TEXT) LIKE ? THEN de.amount ELSE 0 END), 0) AS cur_amt, "
            "COALESCE(SUM(CASE WHEN de.expense_date >= ? AND de.expense_date < ? THEN de.amount ELSE 0 END), 0) AS hist_amt "
            "FROM daily_expenses de "
            "LEFT JOIN categories c ON c.id = de.category_id "
            "LEFT JOIN assets a ON a.id = de.asset_id "
            "WHERE de.ledger_id = ? AND de.expense_type = 'expense' AND de.expense_date >= ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
            "GROUP BY de.category_id, c.name",
            (const char*[]){
                like_pat, hist_start_date, cur_month_start, lid_s, hist_start_date, uid_s, uid_s, NULL});
        if (!rows) {
            return -1;
        }
        size_t n = csilk_json_array_size(rows);
        if (n > 0) {
            mf_insight_cat_budget_row_t* arr = calloc(n, sizeof(mf_insight_cat_budget_row_t));
            if (!arr) {
                csilk_json_free(rows);
                return -1;
            }
            for (size_t i = 0; i < n; i++) {
                csilk_json_t* r = csilk_json_array_get(rows, i);
                arr[i].category_id = db_get_int(r, "category_id");
                copy_str(arr[i].category_name,
                         sizeof(arr[i].category_name),
                         csilk_json_get_string(r, "category_name"));
                arr[i].current_amount = db_get_num(r, "cur_amt");
                arr[i].hist_avg_amount =
                    hist_months > 0 ? (db_get_num(r, "hist_amt") / (double)hist_months) : 0.0;
                arr[i].hist_months = hist_months;
            }
            *out_cats = arr;
            *out_cat_count = n;
        }
        csilk_json_free(rows);
    }
    return 0;
}

int
mf_insight_repo_recent_expenses(void*                      pool,
                                int64_t                    user_id,
                                int64_t                    ledger_id,
                                const char*                date_7d_ago,
                                const char*                date_90d_ago,
                                mf_insight_expense_row_t** out_rows,
                                size_t*                    out_count)
{
    if (!pool || user_id <= 0 || !date_7d_ago || !date_90d_ago || !out_rows || !out_count) {
        return -1;
    }
    *out_rows = NULL;
    *out_count = 0;

    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "WITH cat_stats AS ("
        "  SELECT de.category_id, AVG(de.amount) AS avg_amt, COUNT(*) AS cnt "
        "  FROM daily_expenses de LEFT JOIN assets a ON a.id = de.asset_id "
        "  WHERE de.ledger_id = ? AND de.expense_type = 'expense' AND de.expense_date >= ? "
        "  AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
        "  GROUP BY de.category_id"
        ") "
        "SELECT de.id AS expense_id, de.category_id, COALESCE(c.name, '未分类') AS category_name, "
        "de.amount, de.expense_date, COALESCE(de.note, '') AS note, "
        "COALESCE(cs.avg_amt, 0) AS cat_avg_90d, COALESCE(cs.cnt, 0) AS cat_samples_90d "
        "FROM daily_expenses de "
        "LEFT JOIN categories c ON c.id = de.category_id "
        "LEFT JOIN assets a ON a.id = de.asset_id "
        "LEFT JOIN cat_stats cs ON cs.category_id = de.category_id "
        "WHERE de.ledger_id = ? AND de.expense_type = 'expense' AND de.expense_date >= ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
        "ORDER BY de.expense_date DESC, de.id DESC LIMIT 200",
        (const char*[]){
            lid_s, date_90d_ago, uid_s, uid_s, lid_s, date_7d_ago, uid_s, uid_s, NULL});
    if (!rows) {
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n > 0) {
        mf_insight_expense_row_t* arr = calloc(n, sizeof(mf_insight_expense_row_t));
        if (!arr) {
            csilk_json_free(rows);
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(rows, i);
            arr[i].expense_id = db_get_int(r, "expense_id");
            arr[i].category_id = db_get_int(r, "category_id");
            copy_str(arr[i].category_name,
                     sizeof(arr[i].category_name),
                     csilk_json_get_string(r, "category_name"));
            arr[i].amount = db_get_num(r, "amount");
            copy_str(arr[i].expense_date,
                     sizeof(arr[i].expense_date),
                     csilk_json_get_string(r, "expense_date"));
            copy_str(arr[i].note, sizeof(arr[i].note), csilk_json_get_string(r, "note"));
            arr[i].cat_avg_90d = db_get_num(r, "cat_avg_90d");
            arr[i].cat_samples_90d = (int)db_get_int(r, "cat_samples_90d");
        }
        *out_rows = arr;
        *out_count = n;
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_investment_holdings(void*                      pool,
                                    int64_t                    user_id,
                                    int64_t                    ledger_id,
                                    mf_insight_holding_row_t** out_rows,
                                    size_t*                    out_count)
{
    if (!pool || user_id <= 0 || !out_rows || !out_count) {
        return -1;
    }
    *out_rows = NULL;
    *out_count = 0;

    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT a.id AS asset_id, a.name, COALESCE(a.currency, 'CNY') AS currency, "
        "a.current_value, a.cost_basis, COALESCE(er.rate, 1.0) AS fx_to_cny "
        "FROM assets a "
        "JOIN categories c ON c.id = a.category_id "
        "LEFT JOIN exchange_rates er ON er.base_currency = COALESCE(a.currency, 'CNY') "
        "  AND er.target_currency = 'CNY' "
        "WHERE a.ledger_id = ? AND a.quantity > 0 "
        "AND c.asset_type IN ('stock', 'fund', 'bond', 'crypto') "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
        (const char*[]){lid_s, uid_s, uid_s, NULL});
    if (!rows) {
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n > 0) {
        mf_insight_holding_row_t* arr = calloc(n, sizeof(mf_insight_holding_row_t));
        if (!arr) {
            csilk_json_free(rows);
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(rows, i);
            arr[i].asset_id = db_get_int(r, "asset_id");
            copy_str(arr[i].name, sizeof(arr[i].name), csilk_json_get_string(r, "name"));
            copy_str(arr[i].currency, sizeof(arr[i].currency), csilk_json_get_string(r, "currency"));
            double fx = db_get_num(r, "fx_to_cny");
            if (fx <= 0.0 || strcmp(arr[i].currency, "CNY") == 0) {
                fx = 1.0;
            }
            arr[i].current_value_cny = db_get_num(r, "current_value") * fx;
            arr[i].cost_basis_cny = db_get_num(r, "cost_basis") * fx;
        }
        *out_rows = arr;
        *out_count = n;
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_insight_repo_upcoming_schedules(void*                       pool,
                                   int64_t                     user_id,
                                   int64_t                     ledger_id,
                                   mf_insight_cashflow_row_t** out_schedules,
                                   size_t*                     out_schedule_count,
                                   int64_t*                    out_pending_dca_count,
                                   double*                     out_pending_dca_amount)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    if (out_schedules) *out_schedules = NULL;
    if (out_schedule_count) *out_schedule_count = 0;
    if (out_pending_dca_count) *out_pending_dca_count = 0;
    if (out_pending_dca_amount) *out_pending_dca_amount = 0.0;

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    if (out_schedules && out_schedule_count) {
        csilk_json_t* rows = csilk_db_query_param_json(
            db,
            "SELECT cs.name, cs.frequency, cs.start_date, COALESCE(cs.end_date, '') AS end_date, "
            "cs.expected_amount, cs.flow_type "
            "FROM cashflow_schedules cs "
            "LEFT JOIN assets a ON a.id = cs.source_asset_id "
            "WHERE cs.ledger_id = ? AND cs.status = 'active' "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
            (const char*[]){lid_s, uid_s, uid_s, NULL});
        if (!rows) {
            return -1;
        }
        size_t n = csilk_json_array_size(rows);
        if (n > 0) {
            mf_insight_cashflow_row_t* arr = calloc(n, sizeof(mf_insight_cashflow_row_t));
            if (!arr) {
                csilk_json_free(rows);
                return -1;
            }
            for (size_t i = 0; i < n; i++) {
                csilk_json_t* r = csilk_json_array_get(rows, i);
                copy_str(arr[i].name, sizeof(arr[i].name), csilk_json_get_string(r, "name"));
                copy_str(arr[i].frequency,
                         sizeof(arr[i].frequency),
                         csilk_json_get_string(r, "frequency"));
                copy_str(arr[i].start_date,
                         sizeof(arr[i].start_date),
                         csilk_json_get_string(r, "start_date"));
                copy_str(arr[i].end_date,
                         sizeof(arr[i].end_date),
                         csilk_json_get_string(r, "end_date"));
                arr[i].expected_amount = db_get_num(r, "expected_amount");
                copy_str(arr[i].flow_type,
                         sizeof(arr[i].flow_type),
                         csilk_json_get_string(r, "flow_type"));
            }
            *out_schedules = arr;
            *out_schedule_count = n;
        }
        csilk_json_free(rows);
    }

    {
        csilk_json_t* rows = csilk_db_query_param_json(
            db,
            "SELECT COUNT(*) AS cnt, COALESCE(SUM(de.planned_amount), 0) AS amt "
            "FROM dca_executions de "
            "JOIN dca_plans dp ON dp.id = de.plan_id "
            "LEFT JOIN assets a ON a.id = dp.funding_asset_id "
            "WHERE dp.ledger_id = ? AND dp.status = 'active' AND de.status = 'pending' "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
            (const char*[]){lid_s, uid_s, uid_s, NULL});
        if (!rows) {
            return -1;
        }
        if (csilk_json_array_size(rows) > 0) {
            csilk_json_t* r = csilk_json_array_get(rows, 0);
            if (out_pending_dca_count) *out_pending_dca_count = db_get_int(r, "cnt");
            if (out_pending_dca_amount) *out_pending_dca_amount = db_get_num(r, "amt");
        }
        csilk_json_free(rows);
    }
    return 0;
}

int
mf_insight_repo_monthly_hygiene(void*                       pool,
                                int64_t                     user_id,
                                int64_t                     ledger_id,
                                const char*                 month_prefix,
                                mf_insight_hygiene_stats_t* out_stats)
{
    if (!pool || user_id <= 0 || !month_prefix || !out_stats) {
        return -1;
    }
    memset(out_stats, 0, sizeof(*out_stats));
    char uid_s[32], lid_s[32], like_pat[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    snprintf(like_pat, sizeof(like_pat), "%s%%", month_prefix);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT COUNT(*) AS total_cnt, "
        "COALESCE(SUM(CASE WHEN NOT EXISTS (SELECT 1 FROM expense_tags et WHERE et.expense_id = de.id) "
        "  THEN 1 ELSE 0 END), 0) AS untagged_cnt, "
        "COALESCE(SUM(CASE WHEN de.category_id <= 0 OR c.name IN ('其他', '未分类', 'Other') "
        "  THEN 1 ELSE 0 END), 0) AS uncat_cnt "
        "FROM daily_expenses de "
        "LEFT JOIN categories c ON c.id = de.category_id "
        "LEFT JOIN assets a ON a.id = de.asset_id "
        "WHERE de.ledger_id = ? AND de.expense_type = 'expense' AND CAST(de.expense_date AS TEXT) LIKE ? "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
        (const char*[]){lid_s, like_pat, uid_s, uid_s, NULL});
    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) > 0) {
        csilk_json_t* r = csilk_json_array_get(rows, 0);
        out_stats->total_count = db_get_int(r, "total_cnt");
        out_stats->untagged_count = db_get_int(r, "untagged_cnt");
        out_stats->uncategorized_count = db_get_int(r, "uncat_cnt");
    }
    csilk_json_free(rows);
    return 0;
}
