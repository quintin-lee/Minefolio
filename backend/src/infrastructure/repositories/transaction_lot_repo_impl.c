#include "infrastructure/repositories/transaction_lot_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int64_t
tx_lot_create(csilk_db_pool_t* pool,
              int64_t          user_id,
              int64_t          asset_id,
              int64_t          buy_tx_id,
              const char*      buy_date,
              quantity_t       qty,
              price_t          cost_per_unit,
              money_t          fee)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || buy_tx_id <= 0 || !buy_date || !buy_date[0]) {
        return -1;
    }

    char qty_str[64] = "0.00000000";
    quantity_to_string_fixed(qty, 8, qty_str, sizeof(qty_str));

    char cpu_str[64] = "0.00000000";
    price_to_string_fixed(cost_per_unit, 8, cpu_str, sizeof(cpu_str));

    char fee_str[64] = "0.00";
    money_to_string(fee, fee_str, sizeof(fee_str));

    const char* sql =
        "INSERT INTO transaction_lots "
        "(user_id, asset_id, buy_tx_id, buy_date, original_quantity, remaining_quantity, "
        "cost_per_unit, fee_allocated, status) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'open') RETURNING id";

    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id  },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = buy_tx_id},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = buy_date  },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = qty_str   },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = qty_str   },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = cpu_str   },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = fee_str   },
        csilk_db_params_end(),
    };

    csilk_json_t* res = csilk_db_query_param_json_typed(pool, sql, params);
    int64_t       id = -1;
    if (res && csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
        if (id <= 0) {
            id = -1;
        }
    }
    if (res) {
        csilk_json_free(res);
    }
    return id;
}

csilk_json_t*
tx_lots_get_open(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return NULL;
    }

    const char* sql = db_is_postgres() ? "SELECT id, user_id, asset_id, buy_tx_id, buy_date, "
                                         "CAST(original_quantity AS TEXT) AS original_quantity, "
                                         "CAST(remaining_quantity AS TEXT) AS remaining_quantity, "
                                         "CAST(cost_per_unit AS TEXT) AS cost_per_unit, "
                                         "CAST(fee_allocated AS TEXT) AS fee_allocated, status "
                                         "FROM transaction_lots "
                                         "WHERE user_id=? AND asset_id=? AND status='open' "
                                         "ORDER BY buy_date ASC, id ASC FOR UPDATE"
                                       : "SELECT id, user_id, asset_id, buy_tx_id, buy_date, "
                                         "CAST(original_quantity AS TEXT) AS original_quantity, "
                                         "CAST(remaining_quantity AS TEXT) AS remaining_quantity, "
                                         "CAST(cost_per_unit AS TEXT) AS cost_per_unit, "
                                         "CAST(fee_allocated AS TEXT) AS fee_allocated, status "
                                         "FROM transaction_lots "
                                         "WHERE user_id=? AND asset_id=? AND status='open' "
                                         "ORDER BY buy_date ASC, id ASC";

    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        csilk_db_params_end(),
    };
    return csilk_db_query_param_json_typed(pool, sql, params);
}

int
tx_lot_deduct(csilk_db_pool_t* pool,
              int64_t          user_id,
              int64_t          lot_id,
              quantity_t       deduct_qty,
              quantity_t       new_remaining_qty,
              bool             is_closed)
{
    (void)deduct_qty;
    if (!pool || user_id <= 0 || lot_id <= 0) {
        return -1;
    }

    char rem_qty_str[64] = "0.00000000";
    quantity_to_string_fixed(new_remaining_qty, 8, rem_qty_str, sizeof(rem_qty_str));

    const char* status_str = is_closed ? "closed" : "open";
    const char* sql = "UPDATE transaction_lots SET remaining_quantity=?, status=? WHERE id=? AND "
                      "user_id=? RETURNING id";
    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = rem_qty_str},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = status_str },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = lot_id    },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id   },
        csilk_db_params_end(),
    };

    csilk_json_t* res = csilk_db_query_param_json_typed(pool, sql, params);
    if (!res) {
        return -1;
    }
    int ok = (csilk_json_array_size(res) > 0);
    csilk_json_free(res);
    return ok ? 0 : -1;
}

int
tx_lots_delete_by_asset(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }

    const char*            sql = "DELETE FROM transaction_lots WHERE user_id=? AND asset_id=?";
    const csilk_db_param_t params[] = {
        db_param_i64(user_id), db_param_i64(asset_id), csilk_db_params_end()};

    csilk_json_t* res = csilk_db_query_param_json_typed(pool, sql, params);
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}

int
tx_lots_delete_by_buy_tx(csilk_db_pool_t* pool, int64_t user_id, int64_t buy_tx_id)
{
    if (!pool || user_id <= 0 || buy_tx_id <= 0) {
        return -1;
    }

    const char*            sql = "DELETE FROM transaction_lots WHERE user_id=? AND buy_tx_id=?";
    const csilk_db_param_t params[] = {
        db_param_i64(user_id), db_param_i64(buy_tx_id), csilk_db_params_end()};

    csilk_json_t* res = csilk_db_query_param_json_typed(pool, sql, params);
    if (!res) {
        return -1;
    }
    csilk_json_free(res);
    return 0;
}

int
tx_lots_scale_by_asset(
    csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, decimal_t ratio, bool is_reverse)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || decimal_cmp(ratio, decimal_one()) <= 0) {
        return -1;
    }

    csilk_json_t* lots = tx_lots_get_open(pool, user_id, asset_id);
    if (!lots) {
        return -1;
    }
    size_t n = csilk_json_array_size(lots);

    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* lot_obj = csilk_json_array_get(lots, i);
        int64_t             lot_id = db_get_int(lot_obj, "id");
        decimal_t           orig = db_get_decimal(lot_obj, "original_quantity");
        decimal_t           rem = db_get_decimal(lot_obj, "remaining_quantity");
        decimal_t           cpu = db_get_decimal(lot_obj, "cost_per_unit");

        decimal_t new_orig = decimal_zero();
        decimal_t new_rem = decimal_zero();
        decimal_t new_cpu = decimal_zero();
        decimal_t tmp = decimal_zero();

        if (is_reverse) {
            if (decimal_div(orig, ratio, 8, ROUND_HALF_UP, &new_orig) != DECIMAL_OK ||
                decimal_div(rem, ratio, 8, ROUND_HALF_UP, &new_rem) != DECIMAL_OK ||
                decimal_mul(cpu, ratio, &tmp) != DECIMAL_OK ||
                decimal_round(tmp, 8, ROUND_HALF_UP, &new_cpu) != DECIMAL_OK) {
                csilk_json_free(lots);
                return -1;
            }
        } else {
            if (decimal_mul(orig, ratio, &tmp) != DECIMAL_OK ||
                decimal_round(tmp, 8, ROUND_HALF_UP, &new_orig) != DECIMAL_OK ||
                decimal_mul(rem, ratio, &tmp) != DECIMAL_OK ||
                decimal_round(tmp, 8, ROUND_HALF_UP, &new_rem) != DECIMAL_OK ||
                decimal_div(cpu, ratio, 8, ROUND_HALF_UP, &new_cpu) != DECIMAL_OK) {
                csilk_json_free(lots);
                return -1;
            }
        }

        char orig_str[64], rem_str[64], cpu_str[64];
        decimal_to_string_fixed(new_orig, 8, orig_str, sizeof(orig_str));
        decimal_to_string_fixed(new_rem, 8, rem_str, sizeof(rem_str));
        decimal_to_string_fixed(new_cpu, 8, cpu_str, sizeof(cpu_str));

        const csilk_db_param_t params[] = {
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = orig_str},
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = rem_str },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = cpu_str },
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = lot_id },
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id},
            csilk_db_params_end(),
        };
        csilk_json_t* upd = csilk_db_query_param_json_typed(
            pool,
            "UPDATE transaction_lots SET original_quantity=?, remaining_quantity=?, "
            "cost_per_unit=? WHERE id=? AND user_id=? RETURNING id",
            params);
        if (!upd || csilk_json_array_size(upd) == 0) {
            if (upd) {
                csilk_json_free(upd);
            }
            csilk_json_free(lots);
            return -1;
        }
        csilk_json_free(upd);
    }

    csilk_json_free(lots);
    return 0;
}

char*
tx_lots_serialize_open_json(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return strdup("[]");
    }

    csilk_json_t* lots = tx_lots_get_open(pool, user_id, asset_id);
    if (!lots || csilk_json_array_size(lots) == 0) {
        if (lots) {
            csilk_json_free(lots);
        }
        return strdup("[]");
    }

    char* json_str = csilk_json_serialize(lots, NULL);
    csilk_json_free(lots);
    if (!json_str) {
        return strdup("[]");
    }
    return json_str;
}
