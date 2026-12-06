#pragma once

int
mf_tx_repo_find_by_id(void* db_pool, int64_t user_id, int64_t id, mf_transaction_t* out_tx)
{
    if (!db_pool || user_id <= 0 || id <= 0 || !out_tx) {
        return -1;
    }
    memset(out_tx, 0, sizeof(*out_tx));

    char uid_str[32], id_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(id_str, sizeof(id_str), "%lld", (long long)id);

    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)db_pool,
        "SELECT id, user_id, asset_id, linked_asset_id, parent_tx_id, transaction_type, "
        "amount, price_per_unit, quantity, fee, currency, note, transaction_date, created_at "
        "FROM transactions WHERE id=? AND (user_id=? OR (ledger_id > 0 AND EXISTS "
        "(SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=transactions.ledger_id AND "
        "lm.user_id=?)))",
        (const char*[]){id_str, uid_str, uid_str, NULL});

    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return 1; /* Not found */
    }

    csilk_json_t* row = csilk_json_array_get(res, 0);
    out_tx->id = db_get_int(row, "id");
    out_tx->user_id = db_get_int(row, "user_id");
    out_tx->asset_id = db_get_int(row, "asset_id");
    out_tx->account_id = db_get_int(row, "linked_asset_id");
    out_tx->parent_tx_id = db_get_int(row, "parent_tx_id");

    const char* type = csilk_json_get_string(row, "transaction_type");
    if (type) {
        snprintf(out_tx->type, sizeof(out_tx->type), "%s", type);
    }

    const char* cur_code = csilk_json_get_string(row, "currency");
    if (!cur_code) {
        cur_code = "CNY";
    }
    snprintf(out_tx->fee_currency, sizeof(out_tx->fee_currency), "%s", cur_code);
    currency_t cur = currency_from_str(cur_code);

    quantity_t q = db_get_quantity(row, "quantity");
    if (quantity_is_positive(q)) {
        out_tx->amount = q;
    } else {
        out_tx->amount = db_get_quantity(row, "amount");
    }
    out_tx->price = db_get_price(row, "price_per_unit", cur);
    out_tx->fee = db_get_money(row, "fee", cur);

    const char* note = csilk_json_get_string(row, "note");
    if (note) {
        snprintf(out_tx->note, sizeof(out_tx->note), "%s", note);
    }

    const char* tx_date = csilk_json_get_string(row, "transaction_date");
    if (tx_date) {
        snprintf(out_tx->tx_time, sizeof(out_tx->tx_time), "%s", tx_date);
    }

    const char* cat = csilk_json_get_string(row, "created_at");
    if (cat) {
        snprintf(out_tx->created_at, sizeof(out_tx->created_at), "%s", cat);
    }

    const char* uat = csilk_json_get_string(row, "updated_at");
    if (uat) {
        snprintf(out_tx->updated_at, sizeof(out_tx->updated_at), "%s", uat);
    }

    csilk_json_free(res);
    return 0;
}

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
