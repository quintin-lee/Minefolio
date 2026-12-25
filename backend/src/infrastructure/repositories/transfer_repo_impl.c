/**
 * @file transfer_repo_impl.c
 * @brief 转账仓储 SQL 实现 (Infrastructure Transfer Repository)
 */

#include "infrastructure/repositories/transfer_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

int
mf_transfer_repo_asset_check(csilk_db_pool_t* db_pool,
                             int64_t          user_id,
                             int64_t          from_id,
                             int64_t          to_id)
{
    csilk_db_pool_t* pool = db_pool;
    csilk_json_t*    res = csilk_db_query_param_json_typed(
        pool,
        "SELECT COUNT(*) as cnt FROM assets a "
           "WHERE a.id IN (?, ?) AND ("
           "(a.user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id=a.ledger_id)) OR "
           "EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=a.ledger_id AND _l.owner_id=?) OR "
           "EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=a.ledger_id AND lm.user_id=?))",
        (const csilk_db_param_t[]){db_param_i64(from_id),
                                      db_param_i64(to_id),
                                      db_param_i64(user_id),
                                      db_param_i64(user_id),
                                      db_param_i64(user_id),
                                      csilk_db_params_end()});
    int ok = 0;
    if (res && csilk_json_array_size(res) > 0) {
        ok = (db_get_num(csilk_json_array_get(res, 0), "cnt") == 2);
    }
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int64_t
mf_transfer_repo_insert(csilk_db_pool_t* db_pool, int64_t user_id, const mf_transfer_t* transfer)
{
    csilk_db_pool_t* pool = db_pool;
    char             amt[64];
    snprintf(amt, sizeof(amt), "%.6f", transfer->amount);
    const char*   amt_val = transfer->amount_str[0] ? transfer->amount_str : amt;
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO transfers (user_id, from_asset_id, to_asset_id, amount, currency, "
        "transfer_date, note, ledger_id, from_tx_id, to_tx_id, idempotency_key) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, "
        "COALESCE(NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), (SELECT ledger_id FROM assets WHERE "
        "id=?)), "
        "NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
        "NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
        "NULLIF(?, '')) "
        "RETURNING id",
        (const csilk_db_param_t[]){
            db_param_i64(user_id),
            db_param_i64(transfer->from_asset_id),
            db_param_i64(transfer->to_asset_id),
            db_param_text(amt_val),
            db_param_text(transfer->currency[0] ? transfer->currency : "CNY"),
            db_param_text(transfer->transfer_date),
            db_param_text(transfer->note[0] ? transfer->note : ""),
            db_param_i64(transfer->ledger_id),
            db_param_i64(transfer->from_asset_id),
            db_param_i64(transfer->from_tx_id),
            db_param_i64(transfer->to_tx_id),
            db_param_text(transfer->idempotency_key[0] ? transfer->idempotency_key : ""),
            csilk_db_params_end()});
    int64_t id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return id;
}

int64_t
mf_transfer_repo_insert_out_transaction_fx_str(csilk_db_pool_t* db_pool,
                                               int64_t          user_id,
                                               int64_t          asset_id,
                                               int64_t          linked_asset_id,
                                               const char*      amount_str,
                                               const char*      currency,
                                               const char*      fx_rate_str,
                                               const char*      date,
                                               const char*      note,
                                               int64_t          ledger_id)
{
    csilk_db_pool_t* pool = db_pool;
    const char*      amt = (amount_str && amount_str[0]) ? amount_str : "0";
    const char*      fx_buf = (fx_rate_str && fx_rate_str[0]) ? fx_rate_str : "1.00000000";

    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO transactions (user_id, asset_id, linked_asset_id, source_type, "
        "transaction_type, direction, linked_direction, amount, currency, fx_rate_to_cny, "
        "transaction_date, note, ledger_id) "
        "VALUES (?, ?, ?, 'expense', 'transfer_out', 'out', 'in', ?, ?, ?, ?, ?, "
        "COALESCE(NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), (SELECT ledger_id FROM assets WHERE "
        "id=?))) "
        "RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(user_id),
                                   db_param_i64(asset_id),
                                   db_param_i64(linked_asset_id),
                                   db_param_text(amt),
                                   db_param_text(currency),
                                   db_param_text(fx_buf),
                                   db_param_text(date),
                                   db_param_text(note ? note : ""),
                                   db_param_i64(ledger_id),
                                   db_param_i64(asset_id),
                                   csilk_db_params_end()});
    int64_t id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return id;
}

int64_t
mf_transfer_repo_insert_out_transaction_fx(csilk_db_pool_t* db_pool,
                                           int64_t          user_id,
                                           int64_t          asset_id,
                                           int64_t          linked_asset_id,
                                           double           amount,
                                           const char*      currency,
                                           double           fx_rate_to_cny,
                                           const char*      date,
                                           const char*      note,
                                           int64_t          ledger_id)
{
    char amt[64], fx_buf[32];
    snprintf(amt, sizeof(amt), "%.6f", amount);
    double safe_fx = (isfinite(fx_rate_to_cny) && fx_rate_to_cny > 0.0) ? fx_rate_to_cny : 1.0;
    snprintf(fx_buf, sizeof(fx_buf), "%.8f", safe_fx);
    return mf_transfer_repo_insert_out_transaction_fx_str(
        db_pool, user_id, asset_id, linked_asset_id, amt, currency, fx_buf, date, note, ledger_id);
}

int64_t
mf_transfer_repo_insert_out_transaction(csilk_db_pool_t* db_pool,
                                        int64_t          user_id,
                                        int64_t          asset_id,
                                        int64_t          linked_asset_id,
                                        double           amount,
                                        const char*      currency,
                                        const char*      date,
                                        const char*      note,
                                        int64_t          ledger_id)
{
    return mf_transfer_repo_insert_out_transaction_fx(
        db_pool, user_id, asset_id, linked_asset_id, amount, currency, 1.0, date, note, ledger_id);
}

int64_t
mf_transfer_repo_insert_in_transaction_fx_str(csilk_db_pool_t* db_pool,
                                              int64_t          user_id,
                                              int64_t          asset_id,
                                              int64_t          linked_asset_id,
                                              const char*      amount_str,
                                              const char*      currency,
                                              const char*      fx_rate_str,
                                              const char*      date,
                                              const char*      note,
                                              int64_t          parent_tx_id,
                                              int64_t          ledger_id)
{
    csilk_db_pool_t* pool = db_pool;
    const char*      amt = (amount_str && amount_str[0]) ? amount_str : "0";
    const char*      fx_buf = (fx_rate_str && fx_rate_str[0]) ? fx_rate_str : "1.00000000";

    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO transactions (user_id, asset_id, linked_asset_id, source_type, "
        "transaction_type, direction, linked_direction, amount, currency, fx_rate_to_cny, "
        "transaction_date, note, parent_tx_id, ledger_id) "
        "VALUES (?, ?, ?, 'income', 'transfer_in', 'in', 'out', ?, ?, ?, ?, ?, "
        "NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), "
        "COALESCE(NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), (SELECT ledger_id FROM assets WHERE "
        "id=?))) "
        "RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(user_id),
                                   db_param_i64(asset_id),
                                   db_param_i64(linked_asset_id),
                                   db_param_text(amt),
                                   db_param_text(currency),
                                   db_param_text(fx_buf),
                                   db_param_text(date),
                                   db_param_text(note ? note : ""),
                                   db_param_i64(parent_tx_id),
                                   db_param_i64(ledger_id),
                                   db_param_i64(asset_id),
                                   csilk_db_params_end()});
    int64_t id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return id;
}

int64_t
mf_transfer_repo_insert_in_transaction_fx(csilk_db_pool_t* db_pool,
                                          int64_t          user_id,
                                          int64_t          asset_id,
                                          int64_t          linked_asset_id,
                                          double           amount,
                                          const char*      currency,
                                          double           fx_rate_to_cny,
                                          const char*      date,
                                          const char*      note,
                                          int64_t          parent_tx_id,
                                          int64_t          ledger_id)
{
    char amt[64], fx_buf[32];
    snprintf(amt, sizeof(amt), "%.6f", amount);
    double safe_fx = (isfinite(fx_rate_to_cny) && fx_rate_to_cny > 0.0) ? fx_rate_to_cny : 1.0;
    snprintf(fx_buf, sizeof(fx_buf), "%.8f", safe_fx);
    return mf_transfer_repo_insert_in_transaction_fx_str(db_pool,
                                                         user_id,
                                                         asset_id,
                                                         linked_asset_id,
                                                         amt,
                                                         currency,
                                                         fx_buf,
                                                         date,
                                                         note,
                                                         parent_tx_id,
                                                         ledger_id);
}

int64_t
mf_transfer_repo_insert_in_transaction(csilk_db_pool_t* db_pool,
                                       int64_t          user_id,
                                       int64_t          asset_id,
                                       int64_t          linked_asset_id,
                                       double           amount,
                                       const char*      currency,
                                       const char*      date,
                                       const char*      note,
                                       int64_t          parent_tx_id,
                                       int64_t          ledger_id)
{
    return mf_transfer_repo_insert_in_transaction_fx(db_pool,
                                                     user_id,
                                                     asset_id,
                                                     linked_asset_id,
                                                     amount,
                                                     currency,
                                                     1.0,
                                                     date,
                                                     note,
                                                     parent_tx_id,
                                                     ledger_id);
}

int
transfer_repo_delete_paired(csilk_db_pool_t* pool,
                            int64_t          user_id,
                            int64_t          tx_id,
                            int64_t          from_asset_id,
                            int64_t          to_asset_id,
                            double           amount)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    csilk_json_t* del_res = NULL;
    if (tx_id > 0) {
        del_res =
            csilk_db_query_param_json_typed(pool,
                                            "DELETE FROM transfers WHERE (from_tx_id=? OR "
                                            "to_tx_id=?) AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(
                                                "transfers", "from_asset_id") " RETURNING id",
                                            (const csilk_db_param_t[]){db_param_i64(tx_id),
                                                                       db_param_i64(tx_id),
                                                                       db_param_i64(user_id),
                                                                       db_param_i64(user_id),
                                                                       db_param_i64(user_id),
                                                                       csilk_db_params_end()});
        if (!del_res) {
            return -1;
        }
    }

    int rc = 0;
    if (!del_res || csilk_json_array_size(del_res) == 0) {
        if (from_asset_id > 0 && to_asset_id > 0) {
            char fa_str[32], amt_str[64];
            snprintf(fa_str, sizeof(fa_str), "%lld", (long long)from_asset_id);
            snprintf(amt_str, sizeof(amt_str), "%.6f", amount);
            csilk_json_t* fb_res = csilk_db_query_param_json_typed(
                pool,
                "DELETE FROM transfers WHERE id IN ("
                "  SELECT id FROM transfers WHERE "
                "from_asset_id=? AND to_asset_id=? AND amount=? "
                "AND from_tx_id IS NULL AND to_tx_id IS NULL "
                "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(
                    "transfers", "from_asset_id") "  ORDER BY id DESC LIMIT 1)",
                (const csilk_db_param_t[]){db_param_text(fa_str),
                                           db_param_i64(to_asset_id),
                                           db_param_text(amt_str),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           db_param_i64(user_id),
                                           csilk_db_params_end()});
            if (!fb_res) {
                rc = -1;
            } else {
                csilk_json_free(fb_res);
            }
        }
    }
    if (del_res) {
        csilk_json_free(del_res);
    }
    return rc;
}
