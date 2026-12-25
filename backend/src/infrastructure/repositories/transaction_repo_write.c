#include "infrastructure/repositories/transaction_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include "core/financial/currency.h"
#include "core/financial/quantity.h"
#include "core/financial/price.h"
#include "core/financial/money.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
format_tx_amount_and_qty(
    const mf_transaction_t* tx, char* amt_str, size_t amt_sz, char* qty_str, size_t qty_sz)
{
    quantity_to_string_fixed(tx->amount, 8, qty_str, qty_sz);
    money_t total_m;
    if (decimal_is_positive(tx->price.unit_price) && quantity_is_positive(tx->amount) &&
        price_times_quantity(tx->price, tx->amount, &total_m) == DECIMAL_OK) {
        money_to_string(total_m, amt_str, amt_sz);
    } else {
        quantity_to_string_fixed(tx->amount, 8, amt_str, amt_sz);
    }
}

int
mf_tx_repo_save(csilk_db_pool_t* db_pool, const mf_transaction_t* tx, int64_t* out_id)
{
    if (!db_pool || !tx) {
        return -1;
    }

    char amt_str[64], price_str[64], qty_str[64], fee_str[64];

    format_tx_amount_and_qty(tx, amt_str, sizeof(amt_str), qty_str, sizeof(qty_str));
    price_to_string_fixed(tx->price, 8, price_str, sizeof(price_str));
    money_to_string(tx->fee, fee_str, sizeof(fee_str));

    const char* currency = tx->fee_currency[0] ? tx->fee_currency : "CNY";
    const char* date = tx->tx_time[0] ? tx->tx_time : "2026-01-01";
    const char* note = tx->note;

    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "INSERT INTO transactions (user_id, asset_id, linked_asset_id, parent_tx_id, "
        "transaction_type, "
        "amount, price_per_unit, quantity, fee, currency, note, transaction_date, ledger_id) "
        "VALUES (?, ?, NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0), NULLIF(CAST(NULLIF(?, '') AS "
        "BIGINT), 0), ?, ?, ?, ?, "
        "?, ?, ?, ?, "
        "COALESCE((SELECT ledger_id FROM assets WHERE id = ?), (SELECT id FROM ledgers WHERE "
        "owner_id = ? AND is_default = 1))) RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(tx->user_id),
                                   db_param_i64(tx->asset_id),
                                   db_param_i64(tx->account_id),
                                   db_param_i64(tx->parent_tx_id),
                                   db_param_text(tx->type),
                                   db_param_text(amt_str),
                                   db_param_text(price_str),
                                   db_param_text(qty_str),
                                   db_param_text(fee_str),
                                   db_param_text(currency),
                                   db_param_text(note),
                                   db_param_text(date),
                                   db_param_i64(tx->asset_id),
                                   db_param_i64(tx->user_id),
                                   csilk_db_params_end()});

    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }

    if (out_id) {
        csilk_json_t* row = csilk_json_array_get(res, 0);
        *out_id = db_get_int(row, "id");
    }

    csilk_json_free(res);
    return 0;
}

int
mf_tx_repo_update(csilk_db_pool_t* db_pool, const mf_transaction_t* tx)
{
    if (!db_pool || !tx || tx->id <= 0) {
        return -1;
    }

    char amt_str[64], price_str[64], qty_str[64], fee_str[64];

    format_tx_amount_and_qty(tx, amt_str, sizeof(amt_str), qty_str, sizeof(qty_str));
    price_to_string_fixed(tx->price, 8, price_str, sizeof(price_str));
    money_to_string(tx->fee, fee_str, sizeof(fee_str));

    const char* currency = tx->fee_currency[0] ? tx->fee_currency : "CNY";
    const char* date = tx->tx_time[0] ? tx->tx_time : "2026-01-01";
    const char* note = tx->note;

    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "UPDATE transactions SET asset_id=?, linked_asset_id=NULLIF(CAST(NULLIF(?, '') AS BIGINT), "
        "0), "
        "transaction_type=?, "
        "amount=?, price_per_unit=?, quantity=?, fee=?, currency=?, note=?, transaction_date=?, "
        "updated_at=CURRENT_TIMESTAMP "
        "WHERE id=? AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("transactions",
                                                              "asset_id") " RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(tx->asset_id),
                                   db_param_i64(tx->account_id),
                                   db_param_text(tx->type),
                                   db_param_text(amt_str),
                                   db_param_text(price_str),
                                   db_param_text(qty_str),
                                   db_param_text(fee_str),
                                   db_param_text(currency),
                                   db_param_text(note),
                                   db_param_text(date),
                                   db_param_i64(tx->id),
                                   db_param_i64(tx->user_id),
                                   db_param_i64(tx->user_id),
                                   db_param_i64(tx->user_id),
                                   csilk_db_params_end()});

    int ok = (res && csilk_json_array_size(res) > 0) ? 0 : -1;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int
mf_tx_repo_delete(csilk_db_pool_t* db_pool, int64_t user_id, int64_t id)
{
    return tx_delete(db_pool, user_id, id) ? 0 : -1;
}

int
mf_tx_repo_delete_fee_children(csilk_db_pool_t* db_pool, int64_t user_id, int64_t parent_tx_id)
{
    return tx_delete_fee_children(db_pool, user_id, parent_tx_id) ? 0 : -1;
}

int
tx_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM transactions WHERE id=? AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(
            "transactions", "asset_id") " RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    int ok = res ? csilk_json_array_size(res) > 0 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int64_t
tx_insert_str(csilk_db_pool_t* pool,
              int64_t          user_id,
              int64_t          asset_id,
              int64_t          linked_asset_id,
              int64_t          category_id,
              const char*      source_type,
              const char*      transaction_type,
              const char*      direction,
              const char*      linked_direction,
              const char*      amount_str,
              const char*      price_str,
              const char*      quantity_str,
              const char*      fee_str,
              const char*      currency,
              const char*      date,
              const char*      note)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO transactions "
        "(user_id,asset_id,linked_asset_id,category_id,source_type,transaction_type,direction,"
        "linked_direction,amount,price_per_unit,quantity,fee,currency,transaction_date,note,ledger_"
        "id) "
        "VALUES (?,?,NULLIF(CAST(NULLIF(?, '') AS BIGINT), 0),NULLIF(CAST(NULLIF(?, '') AS "
        "BIGINT), 0),?,?,?, "
        "NULLIF(?, ''),?,?,?,?,?,?,?, "
        "COALESCE((SELECT ledger_id FROM assets WHERE id = ?), (SELECT id FROM ledgers WHERE "
        "owner_id = ? AND is_default = 1))) RETURNING id",
        (const csilk_db_param_t[]){
            db_param_i64(user_id),
            db_param_i64(asset_id),
            db_param_i64(linked_asset_id),
            db_param_i64(category_id),
            db_param_text(source_type),
            db_param_text(transaction_type),
            db_param_text((direction && direction[0]) ? direction : "out"),
            db_param_text((linked_direction && linked_direction[0]) ? linked_direction : ""),
            db_param_text((amount_str && amount_str[0]) ? amount_str : "0"),
            db_param_text((price_str && price_str[0]) ? price_str : "0"),
            db_param_text((quantity_str && quantity_str[0]) ? quantity_str : "0"),
            db_param_text((fee_str && fee_str[0]) ? fee_str : "0"),
            db_param_text(currency ? currency : "CNY"),
            db_param_text(date),
            db_param_text(note ? note : ""),
            db_param_i64(asset_id),
            db_param_i64(user_id),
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

int
tx_update_fx_rate(csilk_db_pool_t* pool, int64_t user_id, int64_t tx_id, double fx_rate)
{
    if (!pool || user_id <= 0 || tx_id <= 0) {
        return -1;
    }
    char rate_str[64];
    snprintf(rate_str, sizeof(rate_str), "%.8f", fx_rate);
    csilk_json_t* fx_res = csilk_db_query_param_json_typed(
        pool,
        "UPDATE transactions SET fx_rate_to_cny = ? WHERE id = ? "
        "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("transactions", "asset_id") " RETURNING id",
        (const csilk_db_param_t[]){db_param_text(rate_str),
                                   db_param_i64(tx_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    if (!fx_res || csilk_json_array_size(fx_res) == 0) {
        if (fx_res) {
            csilk_json_free(fx_res);
        }
        return -1;
    }
    csilk_json_free(fx_res);
    return 0;
}

int
tx_delete_transfer_in_by_parent(csilk_db_pool_t* pool,
                                int64_t          user_id,
                                int64_t          parent_tx_id,
                                int64_t          in_asset_id,
                                int64_t          out_asset_id,
                                double           amount)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    csilk_json_t* in_del = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM transactions WHERE parent_tx_id=? AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL(
            "transactions", "asset_id") " RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(parent_tx_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    if (!in_del) {
        return -1;
    }
    int rc = 0;
    if (csilk_json_array_size(in_del) == 0) {
        char laid_str[32], amt_str[64];
        snprintf(laid_str, sizeof(laid_str), "%lld", (long long)in_asset_id);
        snprintf(amt_str, sizeof(amt_str), "%.6f", amount);
        csilk_json_t* fb_del = csilk_db_query_param_json_typed(
            pool,
            "DELETE FROM transactions WHERE id IN ("
            "  SELECT id FROM transactions WHERE transaction_type='transfer_in' "
            "  AND asset_id=? AND linked_asset_id=? AND amount=? "
            "  AND (parent_tx_id IS NULL OR parent_tx_id = 0) "
            "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("transactions",
                                                       "asset_id") " ORDER BY id DESC LIMIT 1)",
            (const csilk_db_param_t[]){db_param_text(laid_str),
                                       db_param_i64(out_asset_id),
                                       db_param_text(amt_str),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
        if (!fb_del) {
            rc = -1;
        } else {
            csilk_json_free(fb_del);
        }
    }
    csilk_json_free(in_del);
    return rc;
}

int
tx_delete_by_id_or_parent(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM transactions WHERE (id=? OR parent_tx_id=?) "
        "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("transactions", "asset_id"),
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}
