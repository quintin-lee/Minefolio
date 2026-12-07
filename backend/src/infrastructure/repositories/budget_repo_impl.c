#include "infrastructure/repositories/budget_repo_impl.h"
#include "core/financial/decimal.h"
#include "common/db.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static void
fmt_i64(int64_t v, char out[static 32])
{
    snprintf(out, 32, "%lld", (long long)v);
}

csilk_json_t*
mf_budget_repo_list(void* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return csilk_json_array();
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }
    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT b.id, b.user_id, b.ledger_id, b.category_id, "
        "CAST(b.monthly_limit AS TEXT) AS monthly_limit, "
        "CAST(b.alert_threshold_pct AS TEXT) AS alert_threshold_pct, "
        "b.note, b.created_at, b.updated_at, "
        "COALESCE(NULLIF(c.name, ''), CASE WHEN b.category_id = 0 THEN '月度总预算' ELSE '' END) "
        "AS category_name "
        "FROM budgets b "
        "LEFT JOIN categories c ON c.id = b.category_id AND c.user_id = b.user_id "
        "WHERE b.user_id = ? AND b.ledger_id = ? "
        "ORDER BY CASE WHEN b.category_id = 0 THEN 0 ELSE 1 END, b.category_id ASC, b.id ASC",
        (const char*[]){uid_s, lid_s, NULL});
    return rows ? rows : csilk_json_array();
}

csilk_json_t*
mf_budget_repo_get(void* pool, int64_t user_id, int64_t ledger_id, int64_t category_id)
{
    if (!pool || user_id <= 0 || category_id < 0) {
        return NULL;
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }
    char uid_s[32], lid_s[32], cid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    fmt_i64(category_id, cid_s);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT b.id, b.user_id, b.ledger_id, b.category_id, "
        "CAST(b.monthly_limit AS TEXT) AS monthly_limit, "
        "CAST(b.alert_threshold_pct AS TEXT) AS alert_threshold_pct, "
        "b.note, b.created_at, b.updated_at, "
        "COALESCE(NULLIF(c.name, ''), CASE WHEN b.category_id = 0 THEN '月度总预算' ELSE '' END) "
        "AS category_name "
        "FROM budgets b "
        "LEFT JOIN categories c ON c.id = b.category_id AND c.user_id = b.user_id "
        "WHERE b.user_id = ? AND b.ledger_id = ? AND b.category_id = ?",
        (const char*[]){uid_s, lid_s, cid_s, NULL});
    if (!rows || !csilk_json_is_array(rows) || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return NULL;
    }
    csilk_json_t* copy = csilk_json_copy(csilk_json_array_get(rows, 0));
    csilk_json_free(rows);
    return copy;
}

csilk_json_t*
mf_budget_repo_get_by_id(void* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return NULL;
    }
    char uid_s[32], id_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(id, id_s);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT b.id, b.user_id, b.ledger_id, b.category_id, "
        "CAST(b.monthly_limit AS TEXT) AS monthly_limit, "
        "CAST(b.alert_threshold_pct AS TEXT) AS alert_threshold_pct, "
        "b.note, b.created_at, b.updated_at, "
        "COALESCE(NULLIF(c.name, ''), CASE WHEN b.category_id = 0 THEN '月度总预算' ELSE '' END) "
        "AS category_name "
        "FROM budgets b "
        "LEFT JOIN categories c ON c.id = b.category_id AND c.user_id = b.user_id "
        "WHERE b.id = ? AND b.user_id = ?",
        (const char*[]){id_s, uid_s, NULL});
    if (!rows || !csilk_json_is_array(rows) || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return NULL;
    }
    csilk_json_t* copy = csilk_json_copy(csilk_json_array_get(rows, 0));
    csilk_json_free(rows);
    return copy;
}

int
mf_budget_repo_upsert_str(void*       pool,
                          int64_t     user_id,
                          int64_t     ledger_id,
                          int64_t     category_id,
                          const char* monthly_limit_str,
                          const char* alert_threshold_pct_str,
                          const char* note,
                          int64_t*    out_id)
{
    if (!pool || user_id <= 0 || category_id < 0 || !monthly_limit_str || !monthly_limit_str[0]) {
        return -1;
    }
    decimal_t lim_d = decimal_zero();
    if (decimal_from_string(monthly_limit_str, &lim_d) != DECIMAL_OK ||
        !decimal_is_positive(lim_d)) {
        return -1;
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }

    char lim_s[64], thr_s[64];
    if (decimal_to_string_fixed(lim_d, 4, lim_s, sizeof(lim_s)) < 0) {
        return -1;
    }
    snprintf(thr_s, sizeof(thr_s), "80.0000");
    if (alert_threshold_pct_str && alert_threshold_pct_str[0]) {
        decimal_t thr_d = decimal_zero();
        if (decimal_from_string(alert_threshold_pct_str, &thr_d) == DECIMAL_OK &&
            decimal_is_positive(thr_d) && decimal_cmp(thr_d, decimal_from_int(200)) <= 0) {
            (void)decimal_to_string_fixed(thr_d, 4, thr_s, sizeof(thr_s));
        }
    }
    const char* eff_note = note ? note : "";

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             uid_s[32], lid_s[32], cid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    fmt_i64(category_id, cid_s);

    db_tx_scope_t scope;
    if (db_tx_scope_begin(db, "budget_upsert", &scope) != 0) {
        return -1;
    }

    csilk_json_t* existing = csilk_db_query_param_json(
        db,
        "SELECT id FROM budgets WHERE user_id = ? AND ledger_id = ? AND category_id = ?",
        (const char*[]){uid_s, lid_s, cid_s, NULL});
    int64_t existing_id = 0;
    if (existing) {
        if (csilk_json_array_size(existing) > 0) {
            existing_id = db_get_int(csilk_json_array_get(existing, 0), "id");
        }
        csilk_json_free(existing);
    }

    int rc = 0;
    if (existing_id > 0) {
        char id_s[32];
        fmt_i64(existing_id, id_s);
        rc = csilk_db_exec_param(
            db,
            "UPDATE budgets SET monthly_limit = ?, alert_threshold_pct = ?, note = ?, "
            "updated_at = CURRENT_TIMESTAMP WHERE id = ? AND user_id = ?",
            (const char*[]){lim_s, thr_s, eff_note, id_s, uid_s, NULL});
        if (rc == 0 && out_id) {
            *out_id = existing_id;
        }
    } else {
        csilk_json_t* ins = csilk_db_query_param_json(
            db,
            "INSERT INTO budgets (user_id, ledger_id, category_id, monthly_limit, "
            "alert_threshold_pct, note) VALUES (?, ?, ?, ?, ?, ?) RETURNING id",
            (const char*[]){uid_s, lid_s, cid_s, lim_s, thr_s, eff_note, NULL});
        int64_t new_id = 0;
        if (ins) {
            if (csilk_json_array_size(ins) > 0) {
                new_id = db_get_int(csilk_json_array_get(ins, 0), "id");
            }
            csilk_json_free(ins);
        }
        if (new_id <= 0) {
            rc = -1;
        } else if (out_id) {
            *out_id = new_id;
        }
    }

    if (rc != 0) {
        db_tx_scope_rollback(db, &scope);
        return -1;
    }
    if (db_tx_scope_commit(db, &scope) != 0) {
        db_tx_scope_rollback(db, &scope);
        return -1;
    }
    return 0;
}

int
mf_budget_repo_upsert(void*       pool,
                      int64_t     user_id,
                      int64_t     ledger_id,
                      int64_t     category_id,
                      double      monthly_limit,
                      double      alert_threshold_pct,
                      const char* note,
                      int64_t*    out_id)
{
    if (!isfinite(monthly_limit) || monthly_limit <= 0.0) {
        return -1;
    }
    decimal_t lim_d = decimal_zero();
    if (decimal_from_double(monthly_limit, 4, &lim_d) != DECIMAL_OK) {
        return -1;
    }
    char lim_s[64];
    if (decimal_to_string_fixed(lim_d, 4, lim_s, sizeof(lim_s)) < 0) {
        return -1;
    }

    char thr_s[64] = "";
    if (isfinite(alert_threshold_pct) && alert_threshold_pct > 0.0 &&
        alert_threshold_pct <= 200.0) {
        decimal_t thr_d = decimal_zero();
        if (decimal_from_double(alert_threshold_pct, 4, &thr_d) == DECIMAL_OK) {
            (void)decimal_to_string_fixed(thr_d, 4, thr_s, sizeof(thr_s));
        }
    }

    return mf_budget_repo_upsert_str(
        pool, user_id, ledger_id, category_id, lim_s, thr_s, note, out_id);
}

int
mf_budget_repo_delete_by_id(void* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    char uid_s[32], id_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(id, id_s);
    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "DELETE FROM budgets WHERE id = ? AND user_id = ? RETURNING id",
        (const char*[]){id_s, uid_s, NULL});
    if (!res) {
        return -1;
    }
    int rc = csilk_json_array_size(res) > 0 ? 0 : -1;
    csilk_json_free(res);
    return rc;
}

int
mf_budget_repo_delete(
    void* pool, int64_t user_id, int64_t ledger_id, int64_t category_id, int64_t* out_deleted_id)
{
    if (!pool || user_id <= 0 || category_id < 0) {
        return -1;
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }
    char uid_s[32], lid_s[32], cid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    fmt_i64(category_id, cid_s);
    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "DELETE FROM budgets WHERE user_id = ? AND ledger_id = ? AND category_id = ? RETURNING id",
        (const char*[]){uid_s, lid_s, cid_s, NULL});
    if (!res) {
        return -1;
    }
    int64_t did = 0;
    if (csilk_json_array_size(res) > 0) {
        did = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    csilk_json_free(res);
    if (out_deleted_id) {
        *out_deleted_id = did;
    }
    return did > 0 ? 0 : -1;
}
