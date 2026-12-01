#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
mf_portfolio_repo_get_holdings(void*               db_pool,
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
                  " AND c.asset_type IN ('stock','fund','bond','crypto') "
                  "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " ORDER BY a.id ASC");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* hold_rows =
        csilk_db_query_param_json((csilk_db_pool_t*)db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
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
mf_portfolio_repo_get_trade_events(void*                        db_pool,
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
        csilk_db_query_param_json((csilk_db_pool_t*)db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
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

csilk_json_t*
portfolio_repo_get_category_assets(void* pool, int64_t user_id, int64_t ledger_id)
{
    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT c.name as category_name, a.current_value as value, a.currency as "
                  "currency FROM assets a JOIN categories c ON a.category_id=c.id WHERE ");
    append_asset_scope(&qb, user_id, ledger_id);
    mf_sql_append(&qb,
                  " AND c.asset_type NOT IN ('loan','credit_card','other_liability') "
                  "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"));
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_liability_assets(void* pool, int64_t user_id, int64_t ledger_id)
{
    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT a.current_value, a.currency "
                  "FROM assets a JOIN categories c ON a.category_id=c.id WHERE ");
    append_asset_scope(&qb, user_id, ledger_id);
    mf_sql_append(&qb,
                  " AND c.asset_type IN ('loan','credit_card','other_liability') "
                  "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"));
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

static csilk_json_t*
format_recent_tx_rows(csilk_json_t* raw_rows)
{
    if (!raw_rows || !csilk_json_is_array(raw_rows)) {
        return raw_rows;
    }
    size_t        n = csilk_json_array_size(raw_rows);
    csilk_json_t* out = csilk_json_array();
    if (!out) {
        return raw_rows;
    }
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* r = csilk_json_array_get(raw_rows, i);
        if (!r || !csilk_json_is_object(r)) {
            continue;
        }
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_int(item, "id", db_get_int(r, "id"));
        csilk_json_add_string(
            item, "transaction_date", csilk_json_get_string(r, "transaction_date"));
        csilk_json_add_string(
            item, "transaction_type", csilk_json_get_string(r, "transaction_type"));

        int mask_bal =
            (db_get_int(r, "mask_bal_a") != 0 || db_get_int(r, "mask_bal_la") != 0) ? 1 : 0;
        if (mask_bal) {
            csilk_json_add_number(item, "amount", 0.0);
            csilk_json_add_bool(item, "is_balance_masked", true);
        } else {
            csilk_json_add_number(item, "amount", db_get_num(r, "amount"));
            csilk_json_add_bool(item, "is_balance_masked", false);
        }
        csilk_json_add_string(item, "currency", csilk_json_get_string(r, "currency"));
        csilk_json_add_string(item, "asset_name", csilk_json_get_string(r, "asset_name"));
        csilk_json_add_string(item, "category_name", csilk_json_get_string(r, "category_name"));
        csilk_json_array_append(out, item);
    }
    csilk_json_free(raw_rows);
    return out;
}

csilk_json_t*
portfolio_repo_get_recent_transactions(void* pool, int64_t user_id, int64_t ledger_id, int limit)
{
    char             sql[4096];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "SELECT t.id, t.transaction_date, t.transaction_type, t.amount, t.currency, "
        "a.name as asset_name, c.name as category_name, " MF_RBAC_MASK_BALANCE_COL(
            "a") " AS mask_bal_a, " MF_RBAC_MASK_BALANCE_COL("la") " AS mask_bal_la "
                                                                   "FROM transactions t "
                                                                   "LEFT JOIN assets a ON "
                                                                   "t.asset_id=a.id "
                                                                   "LEFT JOIN assets la ON "
                                                                   "t.linked_asset_id=la.id "
                                                                   "LEFT JOIN categories c ON "
                                                                   "t.category_id=c.id WHERE ");
    /* SELECT 中 2 个脱敏列共 4 个 user_id 参数 */
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    append_tx_scope(&qb, user_id, ledger_id);
    mf_sql_append(&qb,
                  " AND " MF_RBAC_ASSET_VISIBLE_SQL("a") " AND " MF_RBAC_ASSET_VISIBLE_SQL(
                      "la") " ORDER BY t.transaction_date DESC, t.id DESC LIMIT ?");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_int(&qb, limit > 0 ? limit : 5);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }

    csilk_json_t* raw_rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    return raw_rows ? format_recent_tx_rows(raw_rows) : NULL;
}

csilk_json_t*
portfolio_repo_get_trend_assets(void* pool, int64_t user_id, int64_t ledger_id)
{
    char             sql[1536];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "SELECT a.id, a.current_value, a.currency, c.asset_type, ");
    mf_sql_append(&qb,
                  db_is_postgres() ? "to_char(a.created_at, 'YYYY-MM-DD') as created_date "
                                   : "date(a.created_at) as created_date ");
    mf_sql_append(&qb, "FROM assets a JOIN categories c ON a.category_id=c.id WHERE ");
    append_asset_scope(&qb, user_id, ledger_id);
    mf_sql_append(&qb, " AND " MF_RBAC_ASSET_UNMASKED_SQL("a"));
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_trend_balance_logs(void*       pool,
                                      int64_t     user_id,
                                      int64_t     ledger_id,
                                      const char* start_date)
{
    bool             is_pg = db_is_postgres();
    char             sql[1536];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "SELECT abl.asset_id, abl.delta, ");
    mf_sql_append(&qb,
                  is_pg ? "to_char(abl.created_at, 'YYYY-MM-DD') as log_date "
                        : "date(abl.created_at) as log_date ");
    mf_sql_append(&qb, "FROM asset_balance_logs abl ");
    mf_sql_append(&qb,
                  ledger_id > 0 ? "JOIN assets a ON abl.asset_id=a.id WHERE "
                                : "LEFT JOIN assets a ON abl.asset_id=a.id WHERE ");
    if (ledger_id > 0) {
        mf_sql_append(&qb, MF_LEDGER_SHARED_BALANCE_LOG_SQL("abl", "a"));
        mf_sql_bind_i64(&qb, ledger_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
        mf_sql_bind_i64(&qb, user_id);
    } else {
        mf_sql_append(&qb, "abl.user_id=?");
        mf_sql_bind_i64(&qb, user_id);
    }
    mf_sql_append(&qb,
                  is_pg
                      ? " AND abl.created_at::date >= ?::date AND " MF_RBAC_ASSET_UNMASKED_SQL("a")
                      : " AND date(abl.created_at) >= ? AND " MF_RBAC_ASSET_UNMASKED_SQL("a"));
    mf_sql_bind_str(&qb, start_date);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_performance_transactions(void* pool, int64_t user_id, int64_t ledger_id)
{
    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT t.id, t.asset_id, a.name as asset_name, t.transaction_type, t.direction, "
                  "t.transaction_date, t.quantity, t.price_per_unit, t.amount, t.fee, t.currency, "
                  "t.parent_tx_id FROM transactions t JOIN assets a ON t.asset_id=a.id WHERE ");
    append_tx_scope(&qb, user_id, ledger_id);
    mf_sql_append(
        &qb,
        " AND (t.parent_tx_id IS NULL OR t.parent_tx_id = 0) "
        "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " ORDER BY t.transaction_date ASC, t.id ASC");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_holdings_raw(void* pool, int64_t user_id, int64_t ledger_id)
{
    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT a.cost_basis, a.current_value, a.currency "
                  "FROM assets a JOIN categories c ON a.category_id=c.id WHERE ");
    append_asset_scope(&qb, user_id, ledger_id);
    mf_sql_append(&qb,
                  " AND c.asset_type IN ('stock','fund','bond','crypto') "
                  "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"));
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_latest_nav_pairs(void* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    char             sql[3072];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "WITH ranked AS ("
                  "  SELECT h.asset_id, "
                  "  CAST(h.price_date AS TEXT) AS price_date, "
                  "  COALESCE(CAST(h.price AS TEXT), '0') AS price, "
                  "  COALESCE(CAST(h.prev_price AS TEXT), '0') AS prev_price, "
                  "  COALESCE(h.is_estimated, 0) AS is_estimated, "
                  "  ROW_NUMBER() OVER (PARTITION BY h.asset_id ORDER BY h.price_date DESC) AS rn "
                  "  FROM asset_price_history h "
                  "  JOIN assets a ON h.asset_id = a.id "
                  "  JOIN categories c ON a.category_id = c.id "
                  "  WHERE ");
    append_asset_scope(&qb, user_id, ledger_id);
    mf_sql_append(&qb,
                  " AND c.asset_type IN ('stock','fund','bond','crypto') "
                  "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                      "a") ") SELECT asset_id, price_date, price, prev_price, is_estimated, rn "
                           "FROM ranked WHERE rn <= 2 ORDER BY asset_id ASC, rn ASC");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_asset_day_trades(void*       pool,
                                    int64_t     user_id,
                                    int64_t     asset_id,
                                    const char* tx_date)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !tx_date || !tx_date[0]) {
        return NULL;
    }
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT t.asset_id, t.transaction_type, "
                  "CAST(t.transaction_date AS TEXT) AS transaction_date, "
                  "CAST(t.quantity AS TEXT) AS quantity, CAST(t.amount AS TEXT) AS amount, "
                  "CAST(t.price_per_unit AS TEXT) AS price_per_unit, "
                  "CAST(t.fee AS TEXT) AS fee, t.currency, "
                  "COALESCE(t.is_opening, 0) AS is_opening "
                  "FROM transactions t "
                  "WHERE t.user_id = ? AND t.asset_id = ? "
                  "AND substr(CAST(t.transaction_date AS TEXT), 1, 10) = ? "
                  "AND (t.parent_tx_id IS NULL OR t.parent_tx_id = 0) "
                  "ORDER BY t.id ASC");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, asset_id);
    mf_sql_bind_str(&qb, tx_date);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

int
portfolio_repo_upsert_daily_pnl(void*       pool,
                                int64_t     user_id,
                                int64_t     ledger_id,
                                int64_t     asset_id,
                                const char* pnl_date,
                                const char* quantity_str,
                                const char* prev_net_value_str,
                                const char* net_value_str,
                                const char* prev_market_value_str,
                                const char* market_value_str,
                                const char* daily_pnl_str,
                                const char* daily_pnl_pct_str,
                                const char* currency,
                                const char* fx_rate_to_cny_str,
                                const char* daily_pnl_cny_str,
                                bool        is_estimated,
                                bool        is_opening_day)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !pnl_date || !pnl_date[0]) {
        return -1;
    }
    char             sql[3584];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb,
        "INSERT INTO holding_daily_pnl "
        "(user_id, ledger_id, asset_id, pnl_date, quantity, prev_net_value, net_value, "
        "prev_market_value, market_value, daily_pnl, daily_pnl_pct, currency, "
        "fx_rate_to_cny, daily_pnl_cny, is_estimated, is_opening_day, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, CURRENT_TIMESTAMP) "
        "ON CONFLICT(user_id, asset_id, pnl_date) DO UPDATE SET "
        "ledger_id = EXCLUDED.ledger_id, "
        "quantity = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.quantity ELSE EXCLUDED.quantity END, "
        "prev_net_value = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.prev_net_value ELSE "
        "EXCLUDED.prev_net_value END, "
        "net_value = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.net_value ELSE EXCLUDED.net_value END, "
        "prev_market_value = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.prev_market_value ELSE "
        "EXCLUDED.prev_market_value END, "
        "market_value = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.market_value ELSE EXCLUDED.market_value "
        "END, "
        "daily_pnl = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.daily_pnl ELSE EXCLUDED.daily_pnl END, "
        "daily_pnl_pct = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.daily_pnl_pct ELSE "
        "EXCLUDED.daily_pnl_pct END, "
        "currency = EXCLUDED.currency, "
        "fx_rate_to_cny = EXCLUDED.fx_rate_to_cny, "
        "daily_pnl_cny = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.daily_pnl_cny ELSE "
        "EXCLUDED.daily_pnl_cny END, "
        "is_estimated = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN 0 ELSE EXCLUDED.is_estimated END, "
        "is_opening_day = CASE WHEN holding_daily_pnl.is_estimated = 0 AND "
        "EXCLUDED.is_estimated = 1 THEN holding_daily_pnl.is_opening_day ELSE "
        "EXCLUDED.is_opening_day END, "
        "updated_at = CURRENT_TIMESTAMP");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, ledger_id > 0 ? ledger_id : 0);
    mf_sql_bind_i64(&qb, asset_id);
    mf_sql_bind_str(&qb, pnl_date);
    mf_sql_bind_str(&qb, (quantity_str && quantity_str[0]) ? quantity_str : "0");
    mf_sql_bind_str(&qb, (prev_net_value_str && prev_net_value_str[0]) ? prev_net_value_str : "0");
    mf_sql_bind_str(&qb, (net_value_str && net_value_str[0]) ? net_value_str : "0");
    mf_sql_bind_str(
        &qb, (prev_market_value_str && prev_market_value_str[0]) ? prev_market_value_str : "0");
    mf_sql_bind_str(&qb, (market_value_str && market_value_str[0]) ? market_value_str : "0");
    mf_sql_bind_str(&qb, (daily_pnl_str && daily_pnl_str[0]) ? daily_pnl_str : "0");
    mf_sql_bind_str(&qb, (daily_pnl_pct_str && daily_pnl_pct_str[0]) ? daily_pnl_pct_str : "0");
    mf_sql_bind_str(&qb, (currency && currency[0]) ? currency : "CNY");
    mf_sql_bind_str(
        &qb, (fx_rate_to_cny_str && fx_rate_to_cny_str[0]) ? fx_rate_to_cny_str : "1.000000");
    mf_sql_bind_str(&qb, (daily_pnl_cny_str && daily_pnl_cny_str[0]) ? daily_pnl_cny_str : "0");
    mf_sql_bind_int(&qb, is_estimated ? 1 : 0);
    mf_sql_bind_int(&qb, is_opening_day ? 1 : 0);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    return csilk_db_exec_param((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_daily_pnl_history(void*       pool,
                                     int64_t     user_id,
                                     int64_t     ledger_id,
                                     int64_t     asset_id,
                                     const char* start_date,
                                     const char* end_date)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    char             sql[3072];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT d.pnl_date, d.asset_id, a.name, COALESCE(a.symbol, '') AS symbol, "
                  "c.asset_type, CAST(d.quantity AS TEXT) AS quantity, "
                  "CAST(d.prev_net_value AS TEXT) AS prev_net_value, "
                  "CAST(d.net_value AS TEXT) AS net_value, "
                  "CAST(d.prev_market_value AS TEXT) AS prev_market_value, "
                  "CAST(d.market_value AS TEXT) AS market_value, "
                  "CAST(d.daily_pnl AS TEXT) AS daily_pnl, "
                  "CAST(d.daily_pnl_pct AS TEXT) AS daily_pnl_pct, "
                  "d.currency, CAST(d.fx_rate_to_cny AS TEXT) AS fx_rate_to_cny, "
                  "CAST(d.daily_pnl_cny AS TEXT) AS daily_pnl_cny, "
                  "COALESCE(d.is_estimated, 0) AS is_estimated, "
                  "COALESCE(d.is_opening_day, 0) AS is_opening_day "
                  "FROM holding_daily_pnl d "
                  "JOIN assets a ON d.asset_id = a.id "
                  "JOIN categories c ON a.category_id = c.id "
                  "WHERE ");
    append_asset_scope(&qb, user_id, ledger_id);
    mf_sql_append(
        &qb, " AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " AND d.pnl_date >= ? AND d.pnl_date <= ?");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_str(&qb, (start_date && start_date[0]) ? start_date : "1970-01-01");
    mf_sql_bind_str(&qb, (end_date && end_date[0]) ? end_date : "9999-12-31");
    if (asset_id > 0) {
        mf_sql_append(&qb, " AND d.asset_id = ?");
        mf_sql_bind_i64(&qb, asset_id);
    }
    mf_sql_append(&qb, " ORDER BY d.pnl_date ASC, d.asset_id ASC");
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_asset_all_trades(void* pool, int64_t user_id, int64_t asset_id)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return NULL;
    }
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT t.asset_id, t.transaction_type, "
                  "substr(CAST(t.transaction_date AS TEXT), 1, 10) AS transaction_date, "
                  "CAST(t.quantity AS TEXT) AS quantity, CAST(t.amount AS TEXT) AS amount, "
                  "CAST(t.price_per_unit AS TEXT) AS price_per_unit, "
                  "CAST(t.fee AS TEXT) AS fee, t.currency, "
                  "COALESCE(t.is_opening, 0) AS is_opening "
                  "FROM transactions t "
                  "WHERE t.user_id = ? AND t.asset_id = ? "
                  "AND (t.parent_tx_id IS NULL OR t.parent_tx_id = 0) "
                  "AND t.transaction_type IN ('buy','sell','income','dividend','interest') "
                  "ORDER BY substr(CAST(t.transaction_date AS TEXT), 1, 10) ASC, t.id ASC");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, asset_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
portfolio_repo_get_asset_price_series(void* pool, int64_t asset_id)
{
    if (!pool || asset_id <= 0) {
        return NULL;
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT CAST(price_date AS TEXT) AS price_date, "
                  "COALESCE(CAST(price AS TEXT), '0') AS price, "
                  "COALESCE(CAST(prev_price AS TEXT), '0') AS prev_price, "
                  "COALESCE(is_estimated, 0) AS is_estimated, currency "
                  "FROM asset_price_history "
                  "WHERE asset_id = ? ORDER BY price_date ASC");
    mf_sql_bind_i64(&qb, asset_id);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }
    return csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

int
portfolio_repo_delete_daily_pnl_from(void*       pool,
                                     int64_t     user_id,
                                     int64_t     asset_id,
                                     const char* from_date)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "DELETE FROM holding_daily_pnl WHERE user_id = ? AND asset_id = ?");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, asset_id);
    if (from_date && strlen(from_date) >= 10) {
        mf_sql_append(&qb, " AND pnl_date >= ?");
        mf_sql_bind_str(&qb, from_date);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    return csilk_db_exec_param((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

int
portfolio_repo_get_latest_daily_pnl_date(
    void* pool, int64_t user_id, int64_t ledger_id, int64_t asset_id, char out_date[16])
{
    if (out_date) {
        out_date[0] = '\0';
    }
    if (!pool || user_id <= 0 || !out_date) {
        return -1;
    }
    char             sql[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT MAX(d.pnl_date) AS latest_date "
                  "FROM holding_daily_pnl d "
                  "JOIN assets a ON d.asset_id = a.id "
                  "WHERE ");
    append_asset_scope(&qb, user_id, ledger_id);
    mf_sql_append(&qb, " AND " MF_RBAC_ASSET_UNMASKED_SQL("a"));
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (asset_id > 0) {
        mf_sql_append(&qb, " AND d.asset_id = ?");
        mf_sql_bind_i64(&qb, asset_id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    csilk_json_t* rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return -1;
    }
    const char* ld = csilk_json_get_string(csilk_json_array_get(rows, 0), "latest_date");
    int         rc = -1;
    if (ld && strlen(ld) >= 10) {
        snprintf(out_date, 16, "%.10s", ld);
        rc = 0;
    }
    csilk_json_free(rows);
    return rc;
}

int64_t
portfolio_repo_count_asset_daily_pnl(void* pool, int64_t user_id, int64_t asset_id)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return 0;
    }
    char ustr[32], astr[32];
    snprintf(ustr, sizeof(ustr), "%lld", (long long)user_id);
    snprintf(astr, sizeof(astr), "%lld", (long long)asset_id);
    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT COUNT(*) AS cnt FROM holding_daily_pnl WHERE user_id = ? AND asset_id = ?",
        (const char*[]){ustr, astr, NULL});
    int64_t cnt = 0;
    if (rows && csilk_json_array_size(rows) > 0) {
        cnt = db_get_int(csilk_json_array_get(rows, 0), "cnt");
    }
    if (rows) {
        csilk_json_free(rows);
    }
    return cnt;
}

int
portfolio_repo_get_asset_latest_price_date(void* pool, int64_t asset_id, char out_date[16])
{
    if (out_date) {
        out_date[0] = '\0';
    }
    if (!pool || asset_id <= 0 || !out_date) {
        return -1;
    }
    char astr[32];
    snprintf(astr, sizeof(astr), "%lld", (long long)asset_id);
    csilk_json_t* rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool,
                                  "SELECT MAX(CAST(price_date AS TEXT)) AS latest_date "
                                  "FROM asset_price_history WHERE asset_id = ?",
                                  (const char*[]){astr, NULL});
    int rc = -1;
    if (rows && csilk_json_array_size(rows) > 0) {
        const char* ld = csilk_json_get_string(csilk_json_array_get(rows, 0), "latest_date");
        if (ld && strlen(ld) >= 10) {
            snprintf(out_date, 16, "%.10s", ld);
            rc = 0;
        }
    }
    if (rows) {
        csilk_json_free(rows);
    }
    return rc;
}
