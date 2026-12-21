/**
 * @file ledger_utils.c
 * @brief 共享账本工具函数实现
 *
 * 从 legacy repository 提取的核心查询函数，供 ledger_engine、ctx.h 等使用。
 */

#include "common/ledger_utils.h"
#include "common/db.h"
#include <stdio.h>
#include <string.h>

int64_t
ledger_get_default(csilk_db_pool_t* pool, int64_t user_id)
{
    if (user_id <= 0) {
        return 0;
    }

    const char* sql =
        "SELECT l.id FROM ledgers l WHERE l.owner_id = ? AND l.is_default = 1 LIMIT 1";
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool, sql, (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    int64_t id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        id = (int64_t)db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }

    if (id <= 0) {
        /* Create default ledger if not exists */
        const char* cr_sql =
            "INSERT INTO ledgers (owner_id, name, description, currency, icon, color, is_default) "
            "VALUES (?, '默认账本', '个人默认账本', 'CNY', 'ph:wallet', '#3b82f6', 1)";
        csilk_json_t* cr_res = csilk_db_query_param_json_typed(
            pool, cr_sql, (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
        if (cr_res) {
            csilk_json_free(cr_res);
        }
        /* Re-query to get the ID */
        res = csilk_db_query_param_json_typed(
            pool, sql, (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
        if (res && csilk_json_array_size(res) > 0) {
            id = (int64_t)db_get_int(csilk_json_array_get(res, 0), "id");
        }
        if (res) {
            csilk_json_free(res);
        }
        if (id > 0) {
            /* Mirror legacy ledger_create: owner membership row, else RBAC 1004 on writes */
            char lid[32];
            snprintf(lid, sizeof(lid), "%lld", (long long)id);
            csilk_json_t* m_res = csilk_db_query_param_json_typed(
                pool,
                "INSERT INTO ledger_members (ledger_id, user_id, role) "
                "VALUES (?, ?, 'owner')",
                (const csilk_db_param_t[]){
                    db_param_text(lid), db_param_i64(user_id), csilk_db_params_end()});
            if (m_res) {
                csilk_json_free(m_res);
            }
        }
    }
    return id;
}

const char*
ledger_get_user_role(
    csilk_db_pool_t* pool, int64_t ledger_id, int64_t user_id, char* out_role, size_t out_len)
{
    const char*   sql = "SELECT role FROM ledger_members WHERE ledger_id = ? AND user_id = ?";
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        sql,
        (const csilk_db_param_t[]){
            db_param_i64(ledger_id), db_param_i64(user_id), csilk_db_params_end()});
    if (res && csilk_json_array_size(res) > 0) {
        const char* r = csilk_json_get_string(csilk_json_array_get(res, 0), "role");
        if (r && out_role && out_len > 0) {
            strncpy(out_role, r, out_len - 1);
            out_role[out_len - 1] = '\0';
        }
        csilk_json_free(res);
        return out_role;
    }
    if (res) {
        csilk_json_free(res);
    }

    /* Fallback: check if user is ledger owner in ledgers table */
    const char*   l_sql = "SELECT owner_id FROM ledgers WHERE id = ?";
    csilk_json_t* l_res = csilk_db_query_param_json_typed(
        pool, l_sql, (const csilk_db_param_t[]){db_param_i64(ledger_id), csilk_db_params_end()});
    if (l_res && csilk_json_array_size(l_res) > 0) {
        int64_t owner_id = (int64_t)db_get_int(csilk_json_array_get(l_res, 0), "owner_id");
        csilk_json_free(l_res);
        if (owner_id == user_id) {
            if (out_role && out_len > 0) {
                strncpy(out_role, "owner", out_len - 1);
                out_role[out_len - 1] = '\0';
            }
            return out_role;
        }
    } else if (l_res) {
        csilk_json_free(l_res);
    }

    return NULL;
}

csilk_json_t*
tx_get_old(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT id, ledger_id, category_id, asset_id, linked_asset_id, transaction_type, "
        "CAST(amount AS TEXT) AS amount, CAST(price_per_unit AS TEXT) AS price_per_unit, "
        "CAST(quantity AS TEXT) AS quantity, CAST(fee AS TEXT) AS fee, currency, "
        "CAST(fx_rate_to_cny AS TEXT) AS fx_rate_to_cny, "
        "transaction_date, note, COALESCE(is_opening, 0) AS is_opening FROM transactions "
        "WHERE id=? AND ("
        "(user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)))) "
        "OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)) "
        "AND _l.owner_id=?) "
        "OR EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)) "
        "AND _lm.user_id=? AND _lm.role IN ('owner', 'editor')))",
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
}

csilk_json_t*
tx_child_fee_rows(csilk_db_pool_t* pool, int64_t user_id, int64_t parent_tx_id)
{
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT id, asset_id, linked_asset_id, CAST(amount AS TEXT) AS amount, "
        "CAST(fee AS TEXT) AS fee, currency, note FROM transactions "
        "WHERE parent_tx_id=? AND transaction_type='fee' AND ("
        "(user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)))) "
        "OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)) "
        "AND _l.owner_id=?) "
        "OR EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)) "
        "AND _lm.user_id=? AND _lm.role IN ('owner', 'editor')))",
        (const csilk_db_param_t[]){db_param_i64(parent_tx_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
}

int
tx_delete_fee_children(csilk_db_pool_t* pool, int64_t user_id, int64_t parent_tx_id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM transactions WHERE parent_tx_id=? AND transaction_type='fee' AND ("
        "(user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)))) "
        "OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)) "
        "AND _l.owner_id=?) "
        "OR EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id = "
        "COALESCE(NULLIF(ledger_id, 0), (SELECT ledger_id FROM assets WHERE id = asset_id)) "
        "AND _lm.user_id=? AND _lm.role IN ('owner', 'editor')))"
        " RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(parent_tx_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    if (!res) {
        return -1;
    }
    int deleted = (int)csilk_json_array_size(res);
    csilk_json_free(res);
    return deleted;
}
