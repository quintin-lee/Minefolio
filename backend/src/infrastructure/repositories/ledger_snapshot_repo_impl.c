#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "infrastructure/repositories/transaction_lot_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
ledger_snapshot_get_latest(csilk_db_pool_t* pool,
                           int64_t          user_id,
                           int64_t          asset_id,
                           const char*      target_date,
                           csilk_json_t**   out_snapshot)
{
    if (!out_snapshot) {
        return -1;
    }
    *out_snapshot = NULL;
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }

    csilk_json_t* res = NULL;
    if (target_date && target_date[0] != '\0') {
        const csilk_db_param_t params[] = {db_param_i64(user_id),
                                           db_param_i64(asset_id),
                                           db_param_text(target_date),
                                           csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, asset_id, snapshot_date, quantity, cost_basis, net_value, "
            "current_value, realized_pnl, balance, tx_checkpoint_date, tx_checkpoint_id, "
            "lots_snapshot_json, created_at "
            "FROM ledger_snapshots "
            "WHERE user_id=? AND asset_id=? AND snapshot_date <= ? "
            "ORDER BY snapshot_date DESC, id DESC LIMIT 1",
            params);
    } else {
        const csilk_db_param_t params[] = {
            db_param_i64(user_id), db_param_i64(asset_id), csilk_db_params_end()};
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, asset_id, snapshot_date, quantity, cost_basis, net_value, "
            "current_value, realized_pnl, balance, tx_checkpoint_date, tx_checkpoint_id, "
            "lots_snapshot_json, created_at "
            "FROM ledger_snapshots "
            "WHERE user_id=? AND asset_id=? "
            "ORDER BY snapshot_date DESC, id DESC LIMIT 1",
            params);
    }

    if (!res) {
        *out_snapshot = NULL;
        return -1;
    }
    if (csilk_json_array_size(res) == 0) {
        csilk_json_free(res);
        *out_snapshot = NULL;
        return 0;
    }

    *out_snapshot = csilk_json_copy((csilk_json_t*)csilk_json_array_get(res, 0));
    csilk_json_free(res);
    return 0;
}

int
ledger_snapshot_save(csilk_db_pool_t*               pool,
                     int64_t                        user_id,
                     int64_t                        asset_id,
                     const char*                    snapshot_date,
                     const ledger_position_state_t* pos,
                     money_t                        balance,
                     const char*                    checkpoint_date,
                     int64_t                        checkpoint_id,
                     const char*                    lots_json)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !snapshot_date || !snapshot_date[0]) {
        return -1;
    }

    char qty_str[64] = "0.00000000";
    char cost_str[64] = "0.00";
    char nv_str[64] = "0.00";
    char cv_str[64] = "0.00";
    char rpnl_str[64] = "0.00";
    char bal_str[64] = "0.00";

    if (pos) {
        quantity_to_string_fixed(pos->quantity, 8, qty_str, sizeof(qty_str));
        money_to_string(pos->cost_basis, cost_str, sizeof(cost_str));
        price_to_string_fixed(pos->net_value, 8, nv_str, sizeof(nv_str));
        money_to_string(pos->current_value, cv_str, sizeof(cv_str));
        money_to_string(pos->realized_pnl, rpnl_str, sizeof(rpnl_str));
    }
    money_to_string(balance, bal_str, sizeof(bal_str));

    const char* ckpt_date =
        (checkpoint_date && checkpoint_date[0]) ? checkpoint_date : snapshot_date;

    char* auto_lots = NULL;
    if (!lots_json) {
        csilk_json_t* cm_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT cost_method FROM assets WHERE id=? AND user_id=?",
            (const csilk_db_param_t[]){
                db_param_i64(asset_id), db_param_i64(user_id), csilk_db_params_end()});
        if (cm_rows && csilk_json_array_size(cm_rows) > 0) {
            const char* cm = csilk_json_get_string(csilk_json_array_get(cm_rows, 0), "cost_method");
            if (cm && strcmp(cm, "fifo") == 0) {
                auto_lots = tx_lots_serialize_open_json(pool, user_id, asset_id);
            }
        }
        if (cm_rows) {
            csilk_json_free(cm_rows);
        }
    }
    const char* lots_str = lots_json ? lots_json : (auto_lots ? auto_lots : "");

    const char* sql = "INSERT INTO ledger_snapshots ("
                      "user_id, asset_id, snapshot_date, quantity, cost_basis, net_value, "
                      "current_value, realized_pnl, balance, tx_checkpoint_date, tx_checkpoint_id, "
                      "lots_snapshot_json) "
                      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, NULLIF(?, '')) "
                      "ON CONFLICT(user_id, asset_id, snapshot_date) DO UPDATE SET "
                      "quantity = excluded.quantity, "
                      "cost_basis = excluded.cost_basis, "
                      "net_value = excluded.net_value, "
                      "current_value = excluded.current_value, "
                      "realized_pnl = excluded.realized_pnl, "
                      "balance = excluded.balance, "
                      "tx_checkpoint_date = excluded.tx_checkpoint_date, "
                      "tx_checkpoint_id = excluded.tx_checkpoint_id, "
                      "lots_snapshot_json = excluded.lots_snapshot_json, "
                      "created_at = CURRENT_TIMESTAMP";

    const csilk_db_param_t params[] = {db_param_i64(user_id),
                                       db_param_i64(asset_id),
                                       db_param_text(snapshot_date),
                                       db_param_text(qty_str),
                                       db_param_text(cost_str),
                                       db_param_text(nv_str),
                                       db_param_text(cv_str),
                                       db_param_text(rpnl_str),
                                       db_param_text(bal_str),
                                       db_param_text(ckpt_date),
                                       db_param_i64(checkpoint_id),
                                       db_param_text(lots_str),
                                       csilk_db_params_end()};

    csilk_json_t* res = csilk_db_query_param_json_typed(pool, sql, params);
    if (auto_lots) {
        free(auto_lots);
    }
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}

int
ledger_snapshot_invalidate_from(csilk_db_pool_t* pool,
                                int64_t          user_id,
                                int64_t          asset_id,
                                const char*      from_date)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !from_date || strlen(from_date) < 10) {
        return -1;
    }

    char from_day[16] = {0};
    snprintf(from_day, sizeof(from_day), "%.10s", from_date);

    const char*            sql = "DELETE FROM ledger_snapshots "
                                 "WHERE asset_id=? AND snapshot_date >= ? "
                                 "AND (user_id=? OR user_id=(SELECT user_id FROM assets WHERE id=?))";
    const csilk_db_param_t params[] = {db_param_i64(asset_id),
                                       db_param_text(from_day),
                                       db_param_i64(user_id),
                                       db_param_i64(asset_id),
                                       csilk_db_params_end()};
    csilk_json_t*          res = csilk_db_query_param_json_typed(pool, sql, params);
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}
