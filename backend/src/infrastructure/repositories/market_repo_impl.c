/** @file market_repo_impl.c @brief Market repository implementation with inlined SQL
 *  注意：tags/嵌套列在 DB层永远是字符串标量，必须 csilk_json_parse一次（见 db.c:122）
 */

#include "infrastructure/repositories/market_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
mf_market_repo_save_exchange_rate_str(void* pool, const char* currency, const char* rate_str)
{
    if (!pool || !currency || !currency[0] || !rate_str || !rate_str[0]) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "INSERT INTO exchange_rates (base_currency, target_currency, rate, updated_at, manual) "
        "VALUES (?, 'CNY', ?, CURRENT_TIMESTAMP, 1) "
        "ON CONFLICT(base_currency, target_currency) DO UPDATE SET rate = excluded.rate, "
        "manual = 1, updated_at = CURRENT_TIMESTAMP",
        (const char*[]){currency, rate_str, NULL});
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

int
mf_market_repo_save_exchange_rate(void* pool, const char* currency, double rate)
{
    if (!pool || !currency || !currency[0] || rate <= 0.0) {
        return -1;
    }
    char rate_str[64];
    snprintf(rate_str, sizeof(rate_str), "%.6f", rate);
    return mf_market_repo_save_exchange_rate_str(pool, currency, rate_str);
}

int
mf_market_repo_record_price_history_ex(void*       pool,
                                       int64_t     asset_id,
                                       const char* date,
                                       price_t     price,
                                       price_t     prev_price,
                                       currency_t  cur,
                                       bool        is_estimated,
                                       const char* price_source)
{
    if (!pool || asset_id <= 0 || !date || !date[0]) {
        return -1;
    }
    char aid_str[32], price_str[64], prev_str[64], est_str[8];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    price_to_string_fixed(price, 8, price_str, sizeof(price_str));
    price_to_string_fixed(prev_price, 8, prev_str, sizeof(prev_str));
    snprintf(est_str, sizeof(est_str), "%d", is_estimated ? 1 : 0);
    const char* currency = currency_code(&cur);
    const char* src = (price_source && price_source[0]) ? price_source : "quote";

    const char* sql =
        "INSERT INTO asset_price_history "
        "(asset_id, price_date, price, currency, prev_price, is_estimated, price_source) "
        "VALUES (?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(asset_id, price_date) DO UPDATE SET "
        "price = CASE WHEN asset_price_history.is_estimated = 0 AND EXCLUDED.is_estimated = 1 "
        "THEN asset_price_history.price ELSE EXCLUDED.price END, "
        "prev_price = CASE WHEN asset_price_history.is_estimated = 0 AND EXCLUDED.is_estimated = 1 "
        "THEN asset_price_history.prev_price "
        "WHEN EXCLUDED.prev_price > 0 THEN EXCLUDED.prev_price "
        "ELSE asset_price_history.prev_price END, "
        "currency = EXCLUDED.currency, "
        "is_estimated = CASE WHEN asset_price_history.is_estimated = 0 AND EXCLUDED.is_estimated = "
        "1 "
        "THEN 0 ELSE EXCLUDED.is_estimated END, "
        "price_source = CASE WHEN asset_price_history.is_estimated = 0 AND EXCLUDED.is_estimated = "
        "1 "
        "THEN asset_price_history.price_source ELSE EXCLUDED.price_source END";
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        sql,
        (const char*[]){aid_str, date, price_str, currency, prev_str, est_str, src, NULL});
}

int
mf_market_repo_correct_price_history(void*       pool,
                                     int64_t     asset_id,
                                     const char* date,
                                     price_t     price,
                                     price_t     prev_price,
                                     currency_t  cur,
                                     const char* price_source)
{
    if (!pool || asset_id <= 0 || !date || !date[0]) {
        return -1;
    }
    char aid_str[32], price_str[64], prev_str[64];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    price_to_string_fixed(price, 8, price_str, sizeof(price_str));
    price_to_string_fixed(prev_price, 8, prev_str, sizeof(prev_str));
    const char* currency = currency_code(&cur);
    const char* src = (price_source && price_source[0]) ? price_source : "history_backfill";

    /* 强制校正：覆盖自动来源记录，但完整保留用户手工修订的净值（price_source='manual'）。 */
    const char* sql =
        "INSERT INTO asset_price_history "
        "(asset_id, price_date, price, currency, prev_price, is_estimated, price_source) "
        "VALUES (?, ?, ?, ?, ?, 0, ?) "
        "ON CONFLICT(asset_id, price_date) DO UPDATE SET "
        "price = CASE WHEN asset_price_history.price_source = 'manual' "
        "THEN asset_price_history.price ELSE EXCLUDED.price END, "
        "prev_price = CASE WHEN asset_price_history.price_source = 'manual' "
        "THEN asset_price_history.prev_price "
        "WHEN EXCLUDED.prev_price > 0 THEN EXCLUDED.prev_price "
        "ELSE asset_price_history.prev_price END, "
        "currency = CASE WHEN asset_price_history.price_source = 'manual' "
        "THEN asset_price_history.currency ELSE EXCLUDED.currency END, "
        "is_estimated = asset_price_history.is_estimated, "
        "price_source = CASE WHEN asset_price_history.price_source = 'manual' "
        "THEN asset_price_history.price_source ELSE EXCLUDED.price_source END";
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        sql,
        (const char*[]){aid_str, date, price_str, currency, prev_str, src, NULL});
}

/* 仅这些自动来源的历史记录可被强制校正清理；initial/manual/未知来源保留。 */
#define MF_CORRECTABLE_PRICE_SOURCES "'history_backfill', 'quote', 'quote_prev'"

int
mf_market_repo_delete_price_history_at(void*       pool,
                                       int64_t     user_id,
                                       int64_t     asset_id,
                                       const char* date)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !date || !date[0]) {
        return -1;
    }
    char aid_str[32], uid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "DELETE FROM asset_price_history WHERE asset_id = ? "
        "AND CAST(price_date AS TEXT) = ? "
        "AND COALESCE(price_source, '') IN (" MF_CORRECTABLE_PRICE_SOURCES ") "
        "AND asset_id IN (SELECT id FROM assets WHERE id = ? AND user_id = ?)",
        (const char*[]){aid_str, date, aid_str, uid_str, NULL});
}

int
mf_market_repo_update_price_history_prev(void*       pool,
                                         int64_t     user_id,
                                         int64_t     asset_id,
                                         const char* date,
                                         price_t     prev_price)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !date || !date[0]) {
        return -1;
    }
    char aid_str[32], uid_str[32], prev_str[64];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    price_to_string_fixed(prev_price, 8, prev_str, sizeof(prev_str));
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "UPDATE asset_price_history SET prev_price = ? "
        "WHERE asset_id = ? AND CAST(price_date AS TEXT) = ? "
        "AND asset_id IN (SELECT id FROM assets WHERE id = ? AND user_id = ?)",
        (const char*[]){prev_str, aid_str, date, aid_str, uid_str, NULL});
}

int
mf_market_repo_record_price_history_if_missing(void*       pool,
                                               int64_t     asset_id,
                                               const char* date,
                                               price_t     price,
                                               currency_t  cur,
                                               const char* price_source)
{
    if (!pool || asset_id <= 0 || !date || !date[0] || !decimal_is_positive(price.unit_price)) {
        return -1;
    }
    char aid_str[32], price_str[64];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    price_to_string_fixed(price, 8, price_str, sizeof(price_str));
    const char* currency = currency_code(&cur);
    const char* src = (price_source && price_source[0]) ? price_source : "quote_prev";

    const char* sql =
        "INSERT INTO asset_price_history "
        "(asset_id, price_date, price, currency, prev_price, is_estimated, price_source) "
        "VALUES (?, ?, ?, ?, 0, 0, ?) "
        "ON CONFLICT(asset_id, price_date) DO NOTHING";
    return csilk_db_exec_param((csilk_db_pool_t*)pool,
                               sql,
                               (const char*[]){aid_str, date, price_str, currency, src, NULL});
}

int
mf_market_repo_get_prev_price(void*       pool,
                              int64_t     asset_id,
                              const char* before_date,
                              price_t*    out_price,
                              char*       out_date,
                              size_t      date_cap)
{
    if (!pool || asset_id <= 0 || !before_date || !before_date[0] || !out_price) {
        return -1;
    }
    if (out_date && date_cap > 0) {
        out_date[0] = '\0';
    }
    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);

    const char*   sql = "SELECT CAST(price_date AS TEXT) AS price_date, "
                        "COALESCE(CAST(price AS TEXT), '0') AS price, currency "
                        "FROM asset_price_history "
                        "WHERE asset_id = ? AND CAST(price_date AS TEXT) < ? "
                        "ORDER BY price_date DESC LIMIT 1";
    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool, sql, (const char*[]){aid_str, before_date, NULL});
    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return -1;
    }

    const csilk_json_t* row = csilk_json_array_get(rows, 0);
    const char*         pd = csilk_json_get_string(row, "price_date");
    const char*         cur_s = csilk_json_get_string(row, "currency");
    currency_t          cur = currency_from_str((cur_s && cur_s[0]) ? cur_s : "CNY");
    *out_price = db_get_price(row, "price", cur);
    if (out_date && date_cap > 0 && pd) {
        snprintf(out_date, date_cap, "%.*s", 10, pd);
    }
    csilk_json_free(rows);
    return decimal_is_positive(out_price->unit_price) ? 0 : -1;
}

int
mf_market_repo_get_day_prev_price(void*       pool,
                                  int64_t     asset_id,
                                  const char* price_date,
                                  price_t*    out_price)
{
    if (!pool || asset_id <= 0 || !price_date || !price_date[0] || !out_price) {
        return -1;
    }
    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);

    const char*   sql = "SELECT COALESCE(CAST(prev_price AS TEXT), '0') AS prev_price, currency "
                        "FROM asset_price_history "
                        "WHERE asset_id = ? AND CAST(price_date AS TEXT) = ? LIMIT 1";
    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool, sql, (const char*[]){aid_str, price_date, NULL});
    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return -1;
    }

    const csilk_json_t* row = csilk_json_array_get(rows, 0);
    const char*         cur_s = csilk_json_get_string(row, "currency");
    currency_t          cur = currency_from_str((cur_s && cur_s[0]) ? cur_s : "CNY");
    *out_price = db_get_price(row, "prev_price", cur);
    csilk_json_free(rows);
    return decimal_is_positive(out_price->unit_price) ? 0 : -1;
}

int
mf_market_repo_record_price_history(
    void* pool, int64_t asset_id, const char* date, price_t price, currency_t cur)
{
    return mf_market_repo_record_price_history_ex(
        pool, asset_id, date, price, price_zero(cur), cur, false, "quote");
}

int
mf_market_repo_update_asset_quote(void* pool, int64_t user_id, int64_t asset_id, price_t price)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }
    char uid_str[32], aid_str[32], price_str[64];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    price_to_string_fixed(price, 8, price_str, sizeof(price_str));

    csilk_json_t* res =
        csilk_db_query_param_json((csilk_db_pool_t*)pool,
                                  "UPDATE assets SET net_value=?, updated_at=CURRENT_TIMESTAMP "
                                  "WHERE id=? AND user_id=? RETURNING id",
                                  (const char*[]){price_str, aid_str, uid_str, NULL});
    int ok = (res && csilk_json_array_size(res) > 0) ? 0 : -1;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

csilk_json_t*
mf_market_repo_price_history_list(void* pool, int64_t user_id, int64_t asset_id, int limit)
{
    char uid_str[32], aid_str[32], lim_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    snprintf(lim_str, sizeof(lim_str), "%d", limit > 0 ? limit : 90);

    const char*   sql = "SELECT h.id, h.asset_id, "
                        "CAST(h.price_date AS TEXT) as price_date, "
                        "COALESCE(CAST(h.price AS TEXT), '0') as price, "
                        "COALESCE(CAST(h.prev_price AS TEXT), '0') as prev_price, "
                        "COALESCE(h.is_estimated, 0) as is_estimated, "
                        "h.currency, "
                        "CAST(h.created_at AS TEXT) as created_at "
                        "FROM asset_price_history h "
                        "JOIN assets a ON h.asset_id = a.id "
                        "WHERE a.user_id = ? AND h.asset_id = ? "
                        "ORDER BY h.price_date ASC LIMIT ?";
    csilk_json_t* raw = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool, sql, (const char*[]){uid_str, aid_str, lim_str, NULL});
    if (!raw) {
        return NULL;
    }
    size_t        n = csilk_json_array_size(raw);
    csilk_json_t* out = csilk_json_array();
    if (!out) {
        return raw;
    }
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* r = csilk_json_array_get(raw, i);
        const char*         cur_s = csilk_json_get_string(r, "currency");
        currency_t          cur = currency_from_str((cur_s && cur_s[0]) ? cur_s : "CNY");
        price_t             px = db_get_price(r, "price", cur);
        price_t             ppx = db_get_price(r, "prev_price", cur);

        csilk_json_t* item = csilk_json_object();
        csilk_json_add_int(item, "id", db_get_int(r, "id"));
        csilk_json_add_int(item, "asset_id", db_get_int(r, "asset_id"));
        csilk_json_add_string(item, "price_date", csilk_json_get_string(r, "price_date"));
        csilk_json_add_number(item, "price", price_to_double(px));
        csilk_json_add_number(item, "prev_price", price_to_double(ppx));
        csilk_json_add_int(item, "is_estimated", db_get_int(r, "is_estimated"));
        csilk_json_add_string(item, "currency", cur_s ? cur_s : "CNY");
        csilk_json_add_string(item, "created_at", csilk_json_get_string(r, "created_at"));
        csilk_json_array_append(out, item);
    }
    csilk_json_free(raw);
    return out;
}

csilk_json_t*
mf_market_repo_price_history_range(
    void* pool, int64_t user_id, int64_t asset_id, const char* start_date, const char* end_date)
{
    char uid_str[32], aid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);

    const char* sql =
        "SELECT h.id, h.asset_id, "
        "CAST(h.price_date AS TEXT) as price_date, "
        "COALESCE(CAST(h.price AS TEXT), '0') as price, "
        "COALESCE(CAST(h.prev_price AS TEXT), '0') as prev_price, "
        "COALESCE(h.is_estimated, 0) as is_estimated, "
        "COALESCE(h.price_source, '') as price_source, "
        "h.currency, "
        "CAST(h.created_at AS TEXT) as created_at "
        "FROM asset_price_history h "
        "JOIN assets a ON h.asset_id = a.id "
        "WHERE h.asset_id = ? AND ("
        "  a.user_id = ? OR (a.ledger_id > 0 AND EXISTS ("
        "    SELECT 1 FROM ledger_members lm WHERE lm.ledger_id = a.ledger_id AND lm.user_id = ?"
        "  ))"
        ") "
        "AND " MF_RBAC_ASSET_VISIBLE_SQL("a") " "
                                              "AND h.price_date >= ? AND h.price_date <= ? "
                                              "ORDER BY h.price_date ASC";
    return csilk_db_query_param_json((csilk_db_pool_t*)pool,
                                     sql,
                                     (const char*[]){aid_str,
                                                     uid_str,
                                                     uid_str,
                                                     uid_str,
                                                     uid_str,
                                                     start_date ? start_date : "1970-01-01",
                                                     end_date ? end_date : "9999-12-31",
                                                     NULL});
}

csilk_json_t*
mf_market_repo_get_indices(void* pool, const char* category)
{
    if (!pool) {
        return NULL;
    }
    char cat_str[64] = "";
    if (category && category[0] && strcmp(category, "all") != 0) {
        snprintf(cat_str, sizeof(cat_str), "%s", category);
    }

    csilk_json_t* raw_rows = NULL;
    if (cat_str[0] != '\0') {
        const char* sql = "SELECT symbol, name, category, region_flag, "
                          "current_price, change_amount, change_percent, "
                          "prev_close, open_price, high_price, low_price, "
                          "currency, quote_time, sparkline, "
                          "CAST(updated_at AS TEXT) as updated_at "
                          "FROM market_indices WHERE category = ? "
                          "ORDER BY symbol ASC";
        raw_rows =
            csilk_db_query_param_json((csilk_db_pool_t*)pool, sql, (const char*[]){cat_str, NULL});
    } else {
        const char* sql = "SELECT symbol, name, category, region_flag, "
                          "current_price, change_amount, change_percent, "
                          "prev_close, open_price, high_price, low_price, "
                          "currency, quote_time, sparkline, "
                          "CAST(updated_at AS TEXT) as updated_at "
                          "FROM market_indices "
                          "ORDER BY CASE category "
                          "WHEN 'cn' THEN 1 "
                          "WHEN 'hk' THEN 2 "
                          "WHEN 'us' THEN 3 "
                          "WHEN 'global' THEN 4 "
                          "WHEN 'crypto' THEN 5 "
                          "ELSE 6 END, symbol ASC";
        raw_rows = csilk_db_query_param_json((csilk_db_pool_t*)pool, sql, (const char*[]){NULL});
    }

    if (!raw_rows) {
        return NULL;
    }

    csilk_json_t* out_arr = csilk_json_array();
    if (csilk_json_is_array(raw_rows)) {
        size_t n = csilk_json_array_size(raw_rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* row = csilk_json_array_get(raw_rows, i);
            csilk_json_t* item = csilk_json_object();

            const char* symbol = csilk_json_get_string(row, "symbol");
            const char* name = csilk_json_get_string(row, "name");
            const char* cat = csilk_json_get_string(row, "category");
            const char* flag = csilk_json_get_string(row, "region_flag");
            const char* cur = csilk_json_get_string(row, "currency");
            const char* qtime = csilk_json_get_string(row, "quote_time");
            const char* utime = csilk_json_get_string(row, "updated_at");

            csilk_json_add_string(item, "symbol", symbol ? symbol : "");
            csilk_json_add_string(item, "name", name ? name : "");
            csilk_json_add_string(item, "category", cat ? cat : "");
            csilk_json_add_string(item, "region_flag", flag ? flag : "");

            csilk_json_add_number(item, "current_price", db_get_num(row, "current_price"));
            csilk_json_add_number(item, "change_amount", db_get_num(row, "change_amount"));
            csilk_json_add_number(item, "change_percent", db_get_num(row, "change_percent"));
            csilk_json_add_number(item, "prev_close", db_get_num(row, "prev_close"));
            csilk_json_add_number(item, "open_price", db_get_num(row, "open_price"));
            csilk_json_add_number(item, "high_price", db_get_num(row, "high_price"));
            csilk_json_add_number(item, "low_price", db_get_num(row, "low_price"));

            csilk_json_add_string(item, "currency", cur ? cur : "CNY");
            csilk_json_add_string(item, "quote_time", qtime ? qtime : "");
            csilk_json_add_string(item, "updated_at", utime ? utime : "");

            const char*   sp_str = csilk_json_get_string(row, "sparkline");
            csilk_json_t* sp_arr = NULL;
            if (sp_str && sp_str[0]) {
                sp_arr = csilk_json_parse(sp_str);
            }
            if (!sp_arr) {
                sp_arr = csilk_json_array();
            }
            csilk_json_add_array(item, "sparkline", sp_arr);

            csilk_json_array_append(out_arr, item);
        }
    }
    csilk_json_free(raw_rows);
    return out_arr;
}

int
mf_market_repo_upsert_index(void*       pool,
                            const char* symbol,
                            const char* name,
                            const char* category,
                            const char* region_flag,
                            double      current_price,
                            double      change_amount,
                            double      change_percent,
                            double      prev_close,
                            double      open_price,
                            double      high_price,
                            double      low_price,
                            const char* currency,
                            const char* quote_time,
                            const char* sparkline_json)
{
    if (!pool || !symbol || !symbol[0]) {
        return -1;
    }

    const char* sql =
        "INSERT INTO market_indices ("
        "symbol, name, category, region_flag, current_price, change_amount, change_percent, "
        "prev_close, open_price, high_price, low_price, currency, quote_time, sparkline, "
        "updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, CURRENT_TIMESTAMP) "
        "ON CONFLICT(symbol) DO UPDATE SET "
        "name=excluded.name, category=excluded.category, region_flag=excluded.region_flag, "
        "current_price=excluded.current_price, change_amount=excluded.change_amount, "
        "change_percent=excluded.change_percent, prev_close=excluded.prev_close, "
        "open_price=excluded.open_price, high_price=excluded.high_price, "
        "low_price=excluded.low_price, "
        "currency=excluded.currency, quote_time=excluded.quote_time, sparkline=excluded.sparkline, "
        "updated_at=CURRENT_TIMESTAMP";

    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_TEXT,   .text_val = symbol},
        {.kind = CSILK_DB_PARAM_TEXT,   .text_val = name ? name : ""},
        {.kind = CSILK_DB_PARAM_TEXT,   .text_val = category ? category : "cn"},
        {.kind = CSILK_DB_PARAM_TEXT,   .text_val = region_flag ? region_flag : ""},
        {.kind = CSILK_DB_PARAM_DOUBLE, .double_val = current_price},
        {.kind = CSILK_DB_PARAM_DOUBLE, .double_val = change_amount},
        {.kind = CSILK_DB_PARAM_DOUBLE, .double_val = change_percent},
        {.kind = CSILK_DB_PARAM_DOUBLE, .double_val = prev_close},
        {.kind = CSILK_DB_PARAM_DOUBLE, .double_val = open_price},
        {.kind = CSILK_DB_PARAM_DOUBLE, .double_val = high_price},
        {.kind = CSILK_DB_PARAM_DOUBLE, .double_val = low_price},
        {.kind = CSILK_DB_PARAM_TEXT,   .text_val = currency ? currency : "CNY"},
        {.kind = CSILK_DB_PARAM_TEXT,   .text_val = quote_time ? quote_time : ""},
        {.kind = CSILK_DB_PARAM_TEXT,   .text_val = sparkline_json ? sparkline_json : "[]"},
        csilk_db_params_end(),
    };

    return csilk_db_exec_param_typed((csilk_db_pool_t*)pool, sql, params);
}

csilk_json_t*
mf_market_repo_get_all_exchange_rates(void* pool)
{
    if (!pool) {
        return NULL;
    }

    /* 权威源语义 (V026):
     *  1. 基础集 = 实时同步表 exchange_rate_history 最新一行的 CNY 折算汇率
     *     (由 scheduler 30min 自动刷新 / 手动 sync 写入), 这是页面展示的权威汇率。
     *  2. 手动钉住 = exchange_rates 中 manual=1 的行 (用户显式 POST 覆盖), 仅对
     *     已存在于基础集的币种做覆盖; manual=0 的 V007 种子行视为陈旧, 不再冒充手动值。
     *
     *  实现: 两条独立查询, 先装实时基础集, 再用手动表覆盖已命中 key (csilk_json_set)。
     */
    const char* live_sql =
        "SELECT target_currency as currency, rate FROM exchange_rate_history "
        "WHERE base_currency = 'CNY' AND rate_date = ("
        "  SELECT MAX(rate_date) FROM exchange_rate_history WHERE base_currency = 'CNY') "
        "AND rate > 0";

    csilk_json_t* out = csilk_json_object();
    csilk_json_add_number(out, "CNY", 1.0);
    csilk_json_add_number(out, "RMB", 1.0);

    csilk_json_t* live_rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, live_sql, (const char*[]){NULL});
    if (live_rows && csilk_json_is_array(live_rows)) {
        size_t n = csilk_json_array_size(live_rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(live_rows, i);
            const char*   cur = csilk_json_get_string(r, "currency");
            double        rate = db_get_num(r, "rate");
            if (cur && cur[0] && rate > 0.0) {
                csilk_json_add_number(out, cur, rate);
            }
        }
    }
    if (live_rows) {
        csilk_json_free(live_rows);
    }

    /* 手动钉住层: 仅 manual=1 的行; csilk_json_add_number 底层 yyjson_mut_obj_add
     * 对已存在 key 语义为覆盖, 故手动值天然压在实时基础集之上 (先到先得 -> 手动优先)。
     * 仅当该币种已存在于实时基础集时才覆盖, 避免手动表凭空引入未知币种。 */
    const char* manual_sql_final =
        "SELECT base_currency as currency, rate FROM exchange_rates "
        "WHERE target_currency = 'CNY' AND rate > 0 AND manual = 1 "
        "UNION ALL "
        "SELECT target_currency as currency, (1.0 / rate) as rate FROM exchange_rates "
        "WHERE base_currency = 'CNY' AND rate > 0 AND manual = 1";

    csilk_json_t* manual_rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, manual_sql_final, (const char*[]){NULL});
    if (manual_rows && csilk_json_is_array(manual_rows)) {
        size_t n = csilk_json_array_size(manual_rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(manual_rows, i);
            const char*   cur = csilk_json_get_string(r, "currency");
            double        rate = db_get_num(r, "rate");
            if (cur && cur[0] && rate > 0.0 && csilk_json_get(out, cur)) {
                csilk_json_add_number(out, cur, rate);
            }
        }
    }
    if (manual_rows) {
        csilk_json_free(manual_rows);
    }

    /* 种子兑底层: 实时同步表与手动钉住层都缺失某币种时 (如全新库尚未同步 / 离线测试
     * 环境 mock 禁用, exchange_rate_history 为空), 用 V007 预置的种子 (manual=0) 兑底,
     * 保证页面始终有可用汇率值。已存在的 key (实时或手动) 不被种子覆盖。 */
    const char* seed_sql =
        "SELECT base_currency as currency, rate FROM exchange_rates "
        "WHERE target_currency = 'CNY' AND rate > 0 AND manual = 0 "
        "UNION ALL "
        "SELECT target_currency as currency, (1.0 / rate) as rate FROM exchange_rates "
        "WHERE base_currency = 'CNY' AND rate > 0 AND manual = 0";

    csilk_json_t* seed_rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, seed_sql, (const char*[]){NULL});
    if (seed_rows && csilk_json_is_array(seed_rows)) {
        size_t n = csilk_json_array_size(seed_rows);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* r = csilk_json_array_get(seed_rows, i);
            const char*   cur = csilk_json_get_string(r, "currency");
            double        rate = db_get_num(r, "rate");
            /* 仅当该币种尚未被实时或手动层填充时才补种子值 */
            if (cur && cur[0] && rate > 0.0 && !csilk_json_get(out, cur)) {
                csilk_json_add_number(out, cur, rate);
            }
        }
    }
    if (seed_rows) {
        csilk_json_free(seed_rows);
    }

    return out;
}

int
mf_market_repo_upsert_index_history(void*       pool,
                                    const char* symbol,
                                    const char* price_date,
                                    double      close_price,
                                    double      prev_close,
                                    const char* currency)
{
    if (!pool || !symbol || !symbol[0] || !price_date || !price_date[0] || close_price <= 0.0) {
        return -1;
    }

    char close_str[64];
    char prev_str[64];
    snprintf(close_str, sizeof(close_str), "%.6f", close_price);
    snprintf(prev_str, sizeof(prev_str), "%.6f", prev_close > 0.0 ? prev_close : 0.0);
    const char* cur = (currency && currency[0]) ? currency : "CNY";

    int rc = csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "INSERT INTO market_index_history (symbol, price_date, close_price, prev_close, currency, "
        "updated_at) VALUES (?, ?, ?, ?, ?, CURRENT_TIMESTAMP) "
        "ON CONFLICT(symbol, price_date) DO UPDATE SET "
        "close_price = excluded.close_price, "
        "prev_close = CASE WHEN excluded.prev_close > 0 THEN excluded.prev_close ELSE "
        "market_index_history.prev_close END, "
        "currency = excluded.currency, "
        "updated_at = CURRENT_TIMESTAMP",
        (const char*[]){symbol, price_date, close_str, prev_str, cur, NULL});
    return (rc >= 0) ? 0 : -1;
}

csilk_json_t*
mf_market_repo_get_index_history(void*       pool,
                                 const char* symbol,
                                 const char* start_date,
                                 const char* end_date)
{
    if (!pool || !symbol || !symbol[0]) {
        return csilk_json_array();
    }

    const char* s_date = (start_date && start_date[0]) ? start_date : "1970-01-01";
    const char* e_date = (end_date && end_date[0]) ? end_date : "2999-12-31";

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT price_date, close_price, prev_close, currency "
        "FROM market_index_history "
        "WHERE symbol = ? AND price_date >= ? AND price_date <= ? "
        "ORDER BY price_date ASC",
        (const char*[]){symbol, s_date, e_date, NULL});
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return csilk_json_array();
    }
    return rows;
}

/* ── Market Source Preferences ── */

int
mf_market_repo_list_source_prefs(void*                    pool,
                                 int64_t                  user_id,
                                 mf_market_source_pref_t* out_prefs,
                                 int                      max_prefs)
{
    if (!pool || user_id <= 0 || !out_prefs || max_prefs <= 0) {
        return 0;
    }

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT id, user_id, source_type, driver_name, priority, enabled, config_json, "
        "created_at, updated_at FROM market_source_prefs WHERE user_id = ? "
        "ORDER BY source_type, priority ASC",
        (const char*[]){uid_str, NULL});
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return 0;
    }

    int count = 0;
    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n && count < max_prefs; i++) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        mf_market_source_pref_t* p = &out_prefs[count];
        memset(p, 0, sizeof(*p));
        p->id = db_get_int(r, "id");
        p->user_id = db_get_int(r, "user_id");
        const char* st = csilk_json_get_string(r, "source_type");
        if (st) strncpy(p->source_type, st, sizeof(p->source_type) - 1);
        const char* dn = csilk_json_get_string(r, "driver_name");
        if (dn) strncpy(p->driver_name, dn, sizeof(p->driver_name) - 1);
        p->priority = db_get_int(r, "priority");
        p->enabled = db_get_bool(r, "enabled");
        const char* cfg = csilk_json_get_string(r, "config_json");
        strncpy(p->config_json, (cfg && cfg[0]) ? cfg : "{}", sizeof(p->config_json) - 1);
        const char* ca = csilk_json_get_string(r, "created_at");
        if (ca) strncpy(p->created_at, ca, sizeof(p->created_at) - 1);
        const char* ua = csilk_json_get_string(r, "updated_at");
        if (ua) strncpy(p->updated_at, ua, sizeof(p->updated_at) - 1);
        count++;
    }

    csilk_json_free(rows);
    return count;
}

int
mf_market_repo_upsert_source_pref(void* pool, const mf_market_source_pref_t* pref)
{
    if (!pool || !pref || pref->user_id <= 0 || !pref->source_type[0] || !pref->driver_name[0]) {
        return -1;
    }

    char uid_str[32], pri_str[8], en_str[4];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)pref->user_id);
    snprintf(pri_str, sizeof(pri_str), "%d", pref->priority);
    snprintf(en_str, sizeof(en_str), "%d", pref->enabled ? 1 : 0);
    const char* cfg = pref->config_json[0] ? pref->config_json : "{}";

    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "INSERT INTO market_source_prefs (user_id, source_type, driver_name, priority, enabled, "
        "config_json) VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(user_id, source_type, driver_name) DO UPDATE SET "
        "priority = excluded.priority, enabled = excluded.enabled, "
        "config_json = excluded.config_json, "
        "updated_at = strftime('%Y-%m-%dT%H:%M:%SZ', 'now')",
        (const char*[]){uid_str, pref->source_type, pref->driver_name, pri_str, en_str, cfg, NULL});
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

int
mf_market_repo_delete_source_pref(void* pool, int64_t user_id, int64_t pref_id)
{
    if (!pool || user_id <= 0 || pref_id <= 0) {
        return -1;
    }
    char uid_str[32], pid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(pid_str, sizeof(pid_str), "%lld", (long long)pref_id);

    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "DELETE FROM market_source_prefs WHERE id = ? AND user_id = ?",
        (const char*[]){pid_str, uid_str, NULL});
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

/* ── Market Source Health ── */

int
mf_market_repo_record_health(void*       pool,
                             const char* driver_name,
                             const char* stat_date,
                             int         total_delta,
                             int         success_delta,
                             int         latency_ms,
                             const char* error_msg)
{
    if (!pool || !driver_name || !driver_name[0] || !stat_date || !stat_date[0]) {
        return -1;
    }

    char total_str[16], success_str[16], lat_str[16];
    snprintf(total_str, sizeof(total_str), "%d", total_delta);
    snprintf(success_str, sizeof(success_str), "%d", success_delta);
    snprintf(lat_str, sizeof(lat_str), "%d", latency_ms);
    const char* err = (error_msg && error_msg[0]) ? error_msg : "";

    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "INSERT INTO market_source_health (driver_name, stat_date, total_calls, success_calls, "
        "avg_latency_ms, last_error) VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(driver_name, stat_date) DO UPDATE SET "
        "total_calls = total_calls + excluded.total_calls, "
        "success_calls = success_calls + excluded.success_calls, "
        "avg_latency_ms = CASE WHEN excluded.avg_latency_ms > 0 THEN "
        "(avg_latency_ms * total_calls + excluded.avg_latency_ms * excluded.total_calls) / "
        "NULLIF(total_calls + excluded.total_calls, 0) ELSE avg_latency_ms END, "
        "last_error = CASE WHEN excluded.last_error != '' THEN excluded.last_error "
        "ELSE last_error END, "
        "updated_at = strftime('%Y-%m-%dT%H:%M:%SZ', 'now')",
        (const char*[]){driver_name, stat_date, total_str, success_str, lat_str, err, NULL});
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

int
mf_market_repo_list_health(void*                      pool,
                           const char*                driver_name,
                           const char*                start_date,
                           const char*                end_date,
                           mf_market_source_health_t* out_rows,
                           int                        max_rows)
{
    if (!pool || !out_rows || max_rows <= 0) {
        return 0;
    }

    const char* s_date = (start_date && start_date[0]) ? start_date : "1970-01-01";
    const char* e_date = (end_date && end_date[0]) ? end_date : "2999-12-31";

    csilk_json_t* rows = NULL;
    if (driver_name && driver_name[0]) {
        rows = csilk_db_query_param_json(
            (csilk_db_pool_t*)pool,
            "SELECT id, driver_name, stat_date, total_calls, success_calls, avg_latency_ms, "
            "last_error, updated_at FROM market_source_health "
            "WHERE driver_name = ? AND stat_date >= ? AND stat_date <= ? "
            "ORDER BY stat_date DESC",
            (const char*[]){driver_name, s_date, e_date, NULL});
    } else {
        rows = csilk_db_query_param_json(
            (csilk_db_pool_t*)pool,
            "SELECT id, driver_name, stat_date, total_calls, success_calls, avg_latency_ms, "
            "last_error, updated_at FROM market_source_health "
            "WHERE stat_date >= ? AND stat_date <= ? "
            "ORDER BY driver_name, stat_date DESC",
            (const char*[]){s_date, e_date, NULL});
    }

    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return 0;
    }

    int count = 0;
    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n && count < max_rows; i++) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        mf_market_source_health_t* h = &out_rows[count];
        memset(h, 0, sizeof(*h));
        h->id = db_get_int(r, "id");
        const char* dn = csilk_json_get_string(r, "driver_name");
        if (dn) strncpy(h->driver_name, dn, sizeof(h->driver_name) - 1);
        const char* sd = csilk_json_get_string(r, "stat_date");
        if (sd) strncpy(h->stat_date, sd, sizeof(h->stat_date) - 1);
        h->total_calls = db_get_int(r, "total_calls");
        h->success_calls = db_get_int(r, "success_calls");
        h->avg_latency_ms = db_get_int(r, "avg_latency_ms");
        const char* le = csilk_json_get_string(r, "last_error");
        if (le) strncpy(h->last_error, le, sizeof(h->last_error) - 1);
        const char* ua = csilk_json_get_string(r, "updated_at");
        if (ua) strncpy(h->updated_at, ua, sizeof(h->updated_at) - 1);
        count++;
    }

    csilk_json_free(rows);
    return count;
}
