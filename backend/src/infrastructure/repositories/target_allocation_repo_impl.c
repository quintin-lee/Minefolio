#include "infrastructure/repositories/target_allocation_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "core/financial/decimal.h"
#include "common/db.h"
#include "common/sql_builder.h"

#include <stdio.h>
#include <string.h>

static void
fmt_i64(int64_t v, char out[static 32])
{
    snprintf(out, 32, "%lld", (long long)v);
}

csilk_json_t*
mf_target_allocation_repo_list(void*       pool,
                               int64_t     user_id,
                               int64_t     ledger_id,
                               const char* dimension)
{
    if (!pool || user_id <= 0 || !dimension || !dimension[0]) {
        return csilk_json_array();
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }

    char uid_s[32];
    char lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT id, bucket_key, CAST(target_weight AS TEXT) AS target_weight, updated_at "
        "FROM target_allocations "
        "WHERE user_id = ? AND ledger_id = ? AND dimension = ? "
        "ORDER BY target_weight DESC, bucket_key ASC",
        (const char*[]){uid_s, lid_s, dimension, NULL});
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return csilk_json_array();
    }
    return rows;
}

int
mf_target_allocation_repo_replace(void*                               pool,
                                  int64_t                             user_id,
                                  int64_t                             ledger_id,
                                  const char*                         dimension,
                                  const mf_target_allocation_entry_t* items,
                                  size_t                              count)
{
    if (!pool || user_id <= 0 || !dimension || !dimension[0]) {
        return -1;
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }

    char uid_s[32];
    char lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    int del_rc = csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "DELETE FROM target_allocations WHERE user_id = ? AND ledger_id = ? AND dimension = ?",
        (const char*[]){uid_s, lid_s, dimension, NULL});
    if (del_rc < 0) {
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        if (!items[i].bucket_key[0] || items[i].target_weight_pct <= 0.0) {
            continue;
        }
        char      w_s[64];
        decimal_t w_dec = decimal_zero();
        if (decimal_from_double(items[i].target_weight_pct, 4, &w_dec) != DECIMAL_OK ||
            decimal_to_string_fixed(w_dec, 4, w_s, sizeof(w_s)) < 0) {
            continue;
        }
        int ins_rc = csilk_db_exec_param(
            (csilk_db_pool_t*)pool,
            "INSERT INTO target_allocations (user_id, ledger_id, dimension, bucket_key, "
            "target_weight, created_at, updated_at) "
            "VALUES (?, ?, ?, ?, ?, CURRENT_TIMESTAMP, CURRENT_TIMESTAMP) "
            "ON CONFLICT(user_id, ledger_id, dimension, bucket_key) DO UPDATE SET "
            "target_weight = excluded.target_weight, updated_at = CURRENT_TIMESTAMP",
            (const char*[]){uid_s, lid_s, dimension, items[i].bucket_key, w_s, NULL});
        if (ins_rc < 0) {
            return -1;
        }
    }

    return 0;
}

csilk_json_t*
mf_target_allocation_repo_get_assets(void* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return csilk_json_array();
    }

    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "SELECT a.id, a.name, COALESCE(a.symbol, '') AS symbol, "
        "COALESCE(a.currency, 'CNY') AS currency, "
        "CAST(a.current_value AS TEXT) AS current_value, "
        "COALESCE(c.asset_type, '') AS asset_type "
        "FROM assets a JOIN categories c ON a.category_id = c.id WHERE ");
    if (ledger_id > 0) {
        mf_sql_append(&qb, MF_LEDGER_SHARED_ACCESS_SQL("a"));
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "a.user_id = ?");
        mf_sql_bind_i64(&qb, user_id);
    }
    mf_sql_append(&qb,
                  " AND a.current_value > 0 "
                  "AND COALESCE(c.asset_type, '') NOT IN ('loan','credit_card','other_liability') "
                  "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"));
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return csilk_json_array();
    }
    csilk_json_t* rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return csilk_json_array();
    }
    return rows;
}
