#pragma once
#include "common/pool_fwd.h"

static void
append_asset_scope(mf_sql_builder_t* qb, int64_t user_id, int64_t ledger_id)
{
    if (ledger_id > 0) {
        mf_sql_append(qb, MF_LEDGER_SHARED_ACCESS_SQL("a"));
        mf_sql_bind_i64(qb, ledger_id);
        mf_sql_bind_i64(qb, user_id);
        mf_sql_bind_i64(qb, user_id);
        mf_sql_bind_i64(qb, user_id);
    } else {
        mf_sql_append(qb, "a.user_id = ?");
        mf_sql_bind_i64(qb, user_id);
    }
}

static void
append_tx_scope(mf_sql_builder_t* qb, int64_t user_id, int64_t ledger_id)
{
    if (ledger_id > 0) {
        mf_sql_append(qb, MF_LEDGER_SHARED_ACCESS_FALLBACK_SQL("t", "a"));
        mf_sql_bind_i64(qb, ledger_id);
        mf_sql_bind_i64(qb, user_id);
        mf_sql_bind_i64(qb, user_id);
        mf_sql_bind_i64(qb, user_id);
    } else {
        mf_sql_append(qb, "t.user_id = ?");
        mf_sql_bind_i64(qb, user_id);
    }
}

int
mf_portfolio_repo_get_holdings(csilk_db_pool_t*               db_pool,
                               int64_t             user_id,
                               int64_t             ledger_id,
                               mf_holding_item_t** out_items,
                               size_t*             out_count)
{
    if (!db_pool || !out_items || !out_count) {
        return -1;
    }
    *out_items = NULL;
    *out_count = 0;

    char             hold_sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, hold_sql, sizeof(hold_sql));
    mf_sql_append(&qb,
                  "SELECT a.id AS asset_id, a.name, COALESCE(a.symbol, '') AS symbol, "
                  "c.asset_type, a.currency, "
                  "CAST(a.quantity AS TEXT) AS quantity, "
                  "CAST(a.net_value AS TEXT) AS net_value, "
                  "CAST(a.cost_basis AS TEXT) AS cost_basis, a.cost_method "
                  "FROM assets a JOIN categories c ON a.category_id = c.id WHERE ");
    append_asset_scope(&qb, user_id, ledger_id);
    mf_sql_append(&qb,
                  " AND " MF_PNL_HOLDING_ASSET_SQL("a", "c") " "
                  "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " ORDER BY a.id ASC");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* hold_rows =
        csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!hold_rows) {
        return -1;
    }

    size_t count = csilk_json_array_size(hold_rows);
    if (count == 0) {
        csilk_json_free(hold_rows);
        return 0;
    }

    mf_holding_item_t* items = (mf_holding_item_t*)calloc(count, sizeof(mf_holding_item_t));
    if (!items) {
        csilk_json_free(hold_rows);
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        csilk_json_t* row = csilk_json_array_get(hold_rows, i);
        items[i].asset_id = (int64_t)db_get_num(row, "asset_id");
        const char* name = csilk_json_get_string(row, "name");
        if (name) {
            snprintf(items[i].name, sizeof(items[i].name), "%s", name);
        }
        const char* sym = csilk_json_get_string(row, "symbol");
        if (sym) {
            snprintf(items[i].symbol, sizeof(items[i].symbol), "%s", sym);
        }
        const char* atype = csilk_json_get_string(row, "asset_type");
        if (atype) {
            snprintf(items[i].asset_type, sizeof(items[i].asset_type), "%s", atype);
        }
        const char* cm = csilk_json_get_string(row, "cost_method");
        snprintf(items[i].cost_method,
                 sizeof(items[i].cost_method),
                 "%s",
                 (cm && cm[0]) ? cm : "weighted_average");
        const char* cur = csilk_json_get_string(row, "currency");
        items[i].currency = currency_from_str(cur ? cur : "CNY");

        items[i].quantity = db_get_quantity(row, "quantity");
        items[i].net_value = db_get_price(row, "net_value", items[i].currency);
        items[i].cost_basis = db_get_money(row, "cost_basis", items[i].currency);
    }

    csilk_json_free(hold_rows);
    *out_items = items;
    *out_count = count;
    return 0;
}

void
mf_portfolio_repo_free_holdings(mf_holding_item_t* items, size_t count)
{
    (void)count;
    if (items) {
        free(items);
    }
}

int
mf_portfolio_repo_get_trade_events(csilk_db_pool_t*                        db_pool,
                                   int64_t                      user_id,
                                   int64_t                      ledger_id,
                                   mf_portfolio_trade_event_t** out_events,
                                   size_t*                      out_count)
{
    if (!db_pool || !out_events || !out_count) {
        return -1;
    }
    *out_events = NULL;
    *out_count = 0;

    char             tx_sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, tx_sql, sizeof(tx_sql));
    mf_sql_append(&qb,
                  "SELECT t.id, t.asset_id, t.transaction_type, "
                  "CAST(t.transaction_date AS TEXT) AS transaction_date, "
                  "CAST(t.quantity AS TEXT) AS quantity, CAST(t.amount AS TEXT) AS amount, "
                  "CAST(t.price_per_unit AS TEXT) AS price_per_unit, "
                  "CAST(t.fee AS TEXT) AS fee, t.currency, "
                  "COALESCE(t.is_opening, 0) AS is_opening FROM transactions t ");
    mf_sql_append(&qb,
                  ledger_id > 0 ? "JOIN assets a ON t.asset_id = a.id WHERE "
                                : "LEFT JOIN assets a ON t.asset_id = a.id WHERE ");
    append_tx_scope(&qb, user_id, ledger_id);
    mf_sql_append(
        &qb,
        " AND (t.parent_tx_id IS NULL OR t.parent_tx_id = 0) "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " ORDER BY t.transaction_date ASC, t.id ASC");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* tx_rows =
        csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!tx_rows) {
        return -1;
    }

    size_t count = csilk_json_array_size(tx_rows);
    if (count == 0) {
        csilk_json_free(tx_rows);
        return 0;
    }

    mf_portfolio_trade_event_t* events =
        (mf_portfolio_trade_event_t*)calloc(count, sizeof(mf_portfolio_trade_event_t));
    if (!events) {
        csilk_json_free(tx_rows);
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        csilk_json_t* row = csilk_json_array_get(tx_rows, i);
        events[i].asset_id = (int64_t)db_get_num(row, "asset_id");
        const char* type = csilk_json_get_string(row, "transaction_type");
        if (type) {
            snprintf(events[i].type, sizeof(events[i].type), "%s", type);
        }
        const char* tdate = csilk_json_get_string(row, "transaction_date");
        if (tdate && tdate[0]) {
            snprintf(events[i].tx_date, sizeof(events[i].tx_date), "%.*s", 10, tdate);
        }
        const char* cur_s = csilk_json_get_string(row, "currency");
        currency_t  cur = currency_from_str(cur_s ? cur_s : "CNY");

        events[i].quantity = db_get_quantity(row, "quantity");
        events[i].amount = db_get_money(row, "amount", cur);
        events[i].price = db_get_price(row, "price_per_unit", cur);
        events[i].fee = db_get_money(row, "fee", cur);
        events[i].is_opening = (db_get_int(row, "is_opening") != 0);
    }

    csilk_json_free(tx_rows);
    *out_events = events;
    *out_count = count;
    return 0;
}

void
mf_portfolio_repo_free_trade_events(mf_portfolio_trade_event_t* events, size_t count)
{
    (void)count;
    if (events) {
        free(events);
    }
}
