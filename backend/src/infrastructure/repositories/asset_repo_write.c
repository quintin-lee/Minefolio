#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "domain/account/rules.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static csilk_json_t*
format_balance_log_rows(csilk_json_t* raw_rows)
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
        csilk_json_add_int(item, "asset_id", db_get_int(r, "asset_id"));
        csilk_json_add_string(item, "asset_name", csilk_json_get_string(r, "asset_name"));
        csilk_json_add_int(item, "user_id", db_get_int(r, "user_id"));

        int mask_bal = db_get_int(r, "mask_balance");
        if (mask_bal != 0) {
            csilk_json_add_number(item, "delta", 0.0);
            csilk_json_add_number(item, "balance_after", 0.0);
            csilk_json_add_bool(item, "is_balance_masked", true);
        } else {
            csilk_json_add_number(item, "delta", db_get_num(r, "delta"));
            csilk_json_add_number(item, "balance_after", db_get_num(r, "balance_after"));
            csilk_json_add_bool(item, "is_balance_masked", false);
        }
        csilk_json_add_string(item, "source_type", csilk_json_get_string(r, "source_type"));
        csilk_json_add_int(item, "source_id", db_get_int(r, "source_id"));
        csilk_json_add_string(item, "note", csilk_json_get_string(r, "note"));
        csilk_json_add_string(item, "created_at", csilk_json_get_string(r, "created_at"));
        csilk_json_array_append(out, item);
    }
    csilk_json_free(raw_rows);
    return out;
}

int
asset_update_position_str(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          int64_t          id,
                          const char*      net_value_str,
                          const char*      quantity_str,
                          const char*      cost_basis_str)
{
    const char*   nv = (net_value_str && net_value_str[0]) ? net_value_str : "0";
    const char*   qty = (quantity_str && quantity_str[0]) ? quantity_str : "0";
    const char*   cb = (cost_basis_str && cost_basis_str[0]) ? cost_basis_str : "0";
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "UPDATE assets SET net_value=?,quantity=?,cost_basis=?,updated_at=CURRENT_TIMESTAMP WHERE "
        "id=? AND " MF_LEDGER_ENTITY_WRITE_SQL("assets") " RETURNING id",
        (const csilk_db_param_t[]){db_param_text(nv),
                                   db_param_text(qty),
                                   db_param_text(cb),
                                   db_param_i64(id),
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

int
asset_update_position(csilk_db_pool_t* pool,
                      int64_t          user_id,
                      int64_t          id,
                      double           net_value,
                      double           quantity,
                      double           cost_basis)
{
    char nv[64], qty[64], cb[64];
    snprintf(nv, sizeof(nv), "%.8f", net_value);
    snprintf(qty, sizeof(qty), "%.8f", quantity);
    snprintf(cb, sizeof(cb), "%.8f", cost_basis);
    return asset_update_position_str(pool, user_id, id, nv, qty, cb);
}

int
asset_has_transactions(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, int* out_flag)
{
    (void)user_id;
    if (!pool || asset_id <= 0 || !out_flag) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT 1 AS hit FROM transactions "
        "WHERE asset_id=? OR linked_asset_id=? LIMIT 1",
        (const csilk_db_param_t[]){
            db_param_i64(asset_id), db_param_i64(asset_id), csilk_db_params_end()});
    *out_flag = (res && csilk_json_array_size(res) > 0) ? 1 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

int
asset_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    csilk_json_t* xres = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM transfers WHERE (from_asset_id=? OR to_asset_id=?) "
        "AND " MF_LEDGER_SHARED_WRITE_FALLBACK_SQL("transfers", "from_asset_id"),
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    if (!xres) {
        return 0;
    }
    csilk_json_free(xres);

    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM assets WHERE id=? AND " MF_LEDGER_ENTITY_WRITE_SQL("assets") " RETURNING id",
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

int
asset_daily_balance_log_sum(csilk_db_pool_t* pool,
                            int64_t          user_id,
                            int64_t          asset_id,
                            const char*      start_date,
                            const char*      end_date,
                            double*          out_sum)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !out_sum) {
        return -1;
    }
    *out_sum = 0.0;

    const char* sql = "SELECT c.asset_type, COALESCE(SUM(abl.delta), 0.0) as total_delta "
                      "FROM asset_balance_logs abl "
                      "JOIN assets a ON abl.asset_id = a.id "
                      "JOIN categories c ON a.category_id = c.id "
                      "WHERE abl.user_id = ? AND abl.asset_id = ? "
                      "AND date(abl.created_at) >= ? AND date(abl.created_at) <= ? "
                      "GROUP BY c.asset_type";

    csilk_json_t* rows = csilk_db_query_param_json_typed(
        pool,
        sql,
        (const csilk_db_param_t[]){db_param_i64(user_id),
                                   db_param_i64(asset_id),
                                   db_param_text(start_date ? start_date : "1970-01-01"),
                                   db_param_text(end_date ? end_date : "9999-12-31"),
                                   csilk_db_params_end()});

    if (!rows) {
        return -1;
    }

    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* row = csilk_json_array_get(rows, i);
        double              delta = db_get_num(row, "total_delta");
        const char*         atype = csilk_json_get_string(row, "asset_type");
        int is_liab = (atype && (strcmp(atype, "loan") == 0 || strcmp(atype, "credit_card") == 0 ||
                                 strcmp(atype, "other_liability") == 0));
        if (is_liab) {
            delta = -delta;
        }
        *out_sum += delta;
    }

    csilk_json_free(rows);
    return 0;
}

int
asset_exists(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT a.id FROM assets a WHERE a.id=? AND ("
        "(a.user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id=a.ledger_id)) OR "
        "EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=a.ledger_id AND _l.owner_id=?) OR "
        "EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=a.ledger_id AND lm.user_id=?))",
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    int ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int64_t
asset_get_account_id(csilk_db_pool_t* pool, int64_t asset_id)
{
    if (!pool || asset_id <= 0) {
        return 0;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT account_id FROM assets WHERE id=?",
        (const csilk_db_param_t[]){db_param_i64(asset_id), csilk_db_params_end()});
    int64_t acct_id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        acct_id = db_get_int(csilk_json_array_get(res, 0), "account_id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return acct_id;
}

int
asset_get_ledger_and_account(csilk_db_pool_t* pool,
                             int64_t          asset_id,
                             int64_t*         out_ledger_id,
                             int64_t*         out_account_id)
{
    if (out_ledger_id) {
        *out_ledger_id = 0;
    }
    if (out_account_id) {
        *out_account_id = 0;
    }
    if (!pool || asset_id <= 0) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT COALESCE(ac.ledger_id, a.ledger_id) AS ledger_id, a.account_id "
        "FROM assets a LEFT JOIN accounts ac ON a.account_id = ac.id "
        "WHERE a.id=?",
        (const csilk_db_param_t[]){db_param_i64(asset_id), csilk_db_params_end()});
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }
    const csilk_json_t* r = csilk_json_array_get(res, 0);
    if (out_ledger_id) {
        *out_ledger_id = db_get_int(r, "ledger_id");
    }
    if (out_account_id) {
        *out_account_id = db_get_int(r, "account_id");
    }
    csilk_json_free(res);
    return 0;
}

int
asset_get_currency_for_user(
    csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, char* out_currency, size_t out_cap)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !out_currency || out_cap == 0) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT a.currency FROM assets a WHERE a.id=? AND ("
        "(a.user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id=a.ledger_id)) OR "
        "EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=a.ledger_id AND _l.owner_id=?) OR "
        "EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=a.ledger_id AND lm.user_id=?))",
        (const csilk_db_param_t[]){db_param_i64(asset_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }
    const char* cur = csilk_json_get_string(csilk_json_array_get(res, 0), "currency");
    int         rc = -1;
    if (cur && cur[0]) {
        snprintf(out_currency, out_cap, "%s", cur);
        rc = 0;
    }
    csilk_json_free(res);
    return rc;
}

char*
asset_get_category_type(csilk_db_pool_t* pool, int64_t user_id, int64_t category_id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT c.asset_type FROM categories c WHERE c.id=? AND ("
        "(c.user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id=c.ledger_id)) OR "
        "EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=c.ledger_id AND _l.owner_id=?) OR "
        "EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=c.ledger_id AND lm.user_id=?))",
        (const csilk_db_param_t[]){db_param_i64(category_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    char* result = NULL;
    if (res && csilk_json_array_size(res) > 0) {
        const char* atype = csilk_json_get_string(csilk_json_array_get(res, 0), "asset_type");
        if (atype) {
            result = strdup(atype);
        }
    }
    if (res) {
        csilk_json_free(res);
    }
    return result;
}

csilk_json_t*
asset_transactions(csilk_db_pool_t* pool, int64_t user_id, int64_t caller_user_id, int64_t asset_id)
{
    int member_view = (caller_user_id > 0 && caller_user_id != user_id);
    /* 成员视图：与资产一致使用 IN(owner, caller) 门控交易行，避免越权读 owner 交易。 */
    if (!member_view) {
        return csilk_db_query_param_json_typed(
            pool,
            "SELECT "
            "t.id,t.asset_id,t.transaction_type,t.amount,t.quantity,t.price_per_unit,t.currency,"
            "t.transaction_date,t.note,COALESCE(t.is_opening, 0) AS is_opening,t.created_at FROM "
            "transactions t "
            "WHERE t.asset_id=? AND (t.user_id=? OR EXISTS ("
            "  SELECT 1 FROM assets a JOIN ledger_members lm ON lm.ledger_id=a.ledger_id "
            "  WHERE a.id=t.asset_id AND lm.user_id=?"
            ")) ORDER BY t.transaction_date DESC",
            (const csilk_db_param_t[]){db_param_i64(asset_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    }
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT "
        "id,asset_id,transaction_type,amount,quantity,price_per_unit,currency,transaction_date,"
        "note,COALESCE(is_opening, 0) AS is_opening,created_at FROM transactions WHERE asset_id=? "
        "AND user_id IN (?,?) ORDER BY "
        "transaction_date DESC",
        (const csilk_db_param_t[]){db_param_i64(asset_id),
                                   db_param_i64(user_id),
                                   db_param_i64(caller_user_id),
                                   csilk_db_params_end()});
}

csilk_json_t*
asset_balance_logs_list_for_ledger(csilk_db_pool_t* pool,
                                   int64_t          user_id,
                                   int64_t          caller_user_id,
                                   int64_t          ledger_id,
                                   int64_t          page,
                                   int64_t          page_size,
                                   const char*      asset_id_str,
                                   int64_t*         total)
{
    int     member_view = (caller_user_id > 0 && caller_user_id != user_id);
    int64_t ruid = member_view ? caller_user_id : user_id;
    int     has_asset = asset_id_str && asset_id_str[0] != '\0';

    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(
        &where,
        " FROM asset_balance_logs abl "
        "LEFT JOIN assets a ON abl.asset_id = a.id "
        "WHERE ((abl.user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id = "
        "a.ledger_id)) OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = a.ledger_id AND "
        "_l.owner_id = ?) OR EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id = "
        "a.ledger_id AND lm.user_id = ?)) AND " MF_RBAC_ASSET_VISIBLE_SQL("a"));
    mf_sql_clause_bind_i64(&where, user_id);
    mf_sql_clause_bind_i64(&where, ruid);
    mf_sql_clause_bind_i64(&where, ruid);
    mf_sql_clause_bind_i64(&where, ruid);
    mf_sql_clause_bind_i64(&where, ruid);
    if (ledger_id > 0) {
        mf_sql_clause_append(
            &where,
            " AND (a.ledger_id=? OR (a.id IS NULL AND abl.user_id=? AND EXISTS ("
            "SELECT 1 FROM ledgers _ld WHERE _ld.id=? AND _ld.owner_id=? AND _ld.is_default=1)))");
        mf_sql_clause_bind_i64(&where, ledger_id);
        mf_sql_clause_bind_i64(&where, ruid);
        mf_sql_clause_bind_i64(&where, ledger_id);
        mf_sql_clause_bind_i64(&where, ruid);
    }
    if (has_asset) {
        mf_sql_clause_append(&where, " AND abl.asset_id=?");
        mf_sql_clause_bind_i64(&where, (int64_t)strtoll(asset_id_str, NULL, 10));
    }
    if (!mf_sql_clause_ok(&where)) {
        return NULL;
    }

    char             data_buf[2048], cnt_buf[1536];
    mf_sql_builder_t data_qb, cnt_qb;
    mf_sql_init(&data_qb, data_buf, sizeof(data_buf));
    mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));

    mf_sql_append(&data_qb,
                  "SELECT abl.id, abl.asset_id, a.name AS asset_name, abl.user_id, "
                  "abl.delta, abl.balance_after, abl.source_type, abl.source_id, "
                  "abl.note, abl.created_at, " MF_RBAC_MASK_BALANCE_COL("a") " AS mask_balance");
    mf_sql_bind_i64(&data_qb, ruid);
    mf_sql_bind_i64(&data_qb, ruid);
    mf_sql_append_clause(&data_qb, &where);
    mf_sql_append(&data_qb, " ORDER BY abl.created_at DESC LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&data_qb, page_size);
    mf_sql_bind_i64(&data_qb, (page - 1) * page_size);

    mf_sql_append(&cnt_qb, "SELECT COUNT(*) AS cnt");
    mf_sql_append_clause(&cnt_qb, &where);

    if (!mf_sql_ok(&data_qb) || !mf_sql_ok(&cnt_qb)) {
        return NULL;
    }

    csilk_json_t* result =
        csilk_db_query_param_json(pool, mf_sql_str(&data_qb), mf_sql_params(&data_qb));
    if (total) {
        *total = 0;
    }
    if (result == NULL) {
        return NULL;
    }

    csilk_json_t* cnt_res =
        csilk_db_query_param_json(pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
    if (total && cnt_res && csilk_json_array_size(cnt_res) > 0) {
        *total = db_get_int(csilk_json_array_get(cnt_res, 0), "cnt");
    }
    if (cnt_res) {
        csilk_json_free(cnt_res);
    }

    return format_balance_log_rows(result);
}

csilk_json_t*
asset_balance_logs_list(csilk_db_pool_t* pool,
                        int64_t          user_id,
                        int64_t          caller_user_id,
                        int64_t          page,
                        int64_t          page_size,
                        const char*      asset_id_str,
                        int64_t*         total)
{
    return asset_balance_logs_list_for_ledger(
        pool, user_id, caller_user_id, 0, page, page_size, asset_id_str, total);
}

/* --- Domain repository implementation (mf_asset_repo_*) --- */

int
mf_asset_repo_find_by_id(csilk_db_pool_t* db_pool,
                         int64_t          user_id,
                         int64_t          id,
                         mf_asset_t*      out_asset)
{
    if (!out_asset || !db_pool) {
        return -1;
    }
    memset(out_asset, 0, sizeof(*out_asset));
    csilk_json_t* res = asset_get_raw(db_pool, user_id, id);
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return 1;
    }
    csilk_json_t* r = csilk_json_array_get(res, 0);
    out_asset->id = db_get_int(r, "id");
    out_asset->user_id = user_id;
    out_asset->category_id = db_get_int(r, "category_id");
    out_asset->account_id = db_get_int(r, "account_id");
    const char* s = csilk_json_get_string(r, "name");
    if (s) {
        snprintf(out_asset->name, sizeof(out_asset->name), "%s", s);
    }
    s = csilk_json_get_string(r, "account_no");
    if (s) {
        snprintf(out_asset->account_no, sizeof(out_asset->account_no), "%s", s);
    }
    s = csilk_json_get_string(r, "symbol");
    if (s) {
        snprintf(out_asset->symbol, sizeof(out_asset->symbol), "%s", s);
    }
    s = csilk_json_get_string(r, "quote_source");
    if (s) {
        snprintf(out_asset->quote_source, sizeof(out_asset->quote_source), "%s", s);
    }
    s = csilk_json_get_string(r, "currency");
    if (s) {
        out_asset->currency = currency_from_str(s);
    } else {
        out_asset->currency = currency_from_str("CNY");
    }
    currency_t cur = out_asset->currency;
    out_asset->current_value = db_get_money(r, "current_value", cur);
    s = csilk_json_get_string(r, "note");
    if (s) {
        snprintf(out_asset->note, sizeof(out_asset->note), "%s", s);
    }
    out_asset->quantity = db_get_quantity(r, "quantity");
    out_asset->cost_basis = db_get_money(r, "cost_basis", cur);
    out_asset->net_value = db_get_price(r, "net_value", cur);
    s = csilk_json_get_string(r, "cost_method");
    if (s && s[0]) {
        snprintf(out_asset->cost_method, sizeof(out_asset->cost_method), "%s", s);
    } else {
        snprintf(out_asset->cost_method, sizeof(out_asset->cost_method), "weighted_average");
    }
    csilk_json_free(res);
    return 0;
}

int
mf_asset_repo_save(csilk_db_pool_t* db_pool, const mf_asset_t* asset, int64_t* out_id)
{
    if (!db_pool || !asset) {
        return -1;
    }
    char cv_str[64], qty_str[64], cb_str[64], nv_str[64];
    money_to_string(asset->current_value, cv_str, sizeof(cv_str));
    quantity_to_string_fixed(asset->quantity, 8, qty_str, sizeof(qty_str));
    money_to_string(asset->cost_basis, cb_str, sizeof(cb_str));
    price_to_string_fixed(asset->net_value, 8, nv_str, sizeof(nv_str));

    int64_t id = asset_insert_str(db_pool,
                                  asset->user_id,
                                  asset->category_id,
                                  asset->account_id,
                                  asset->name,
                                  asset->account_no,
                                  cv_str,
                                  currency_code(&asset->currency),
                                  asset->note,
                                  qty_str,
                                  cb_str,
                                  nv_str,
                                  asset->symbol,
                                  asset->quote_source,
                                  asset->cost_method);
    if (id <= 0) {
        return -1;
    }
    if (out_id) {
        *out_id = id;
    }
    return 0;
}

int
mf_asset_repo_update_basic(csilk_db_pool_t* db_pool, const mf_asset_t* asset)
{
    if (!db_pool || !asset || asset->id <= 0) {
        return -1;
    }
    char cv_str[64];
    money_to_string(asset->current_value, cv_str, sizeof(cv_str));
    return asset_update_basic_str(db_pool,
                                  asset->user_id,
                                  asset->id,
                                  asset->name,
                                  asset->account_no,
                                  cv_str,
                                  currency_code(&asset->currency),
                                  asset->note,
                                  asset->symbol,
                                  asset->quote_source);
}

int
mf_asset_repo_update_position(csilk_db_pool_t* db_pool,
                              int64_t          user_id,
                              int64_t          id,
                              price_t          net_value,
                              quantity_t       quantity,
                              money_t          cost_basis)
{
    if (!db_pool || id <= 0) {
        return -1;
    }
    char nv_str[64], qty_str[64], cb_str[64];
    price_to_string_fixed(net_value, 8, nv_str, sizeof(nv_str));
    quantity_to_string_fixed(quantity, 8, qty_str, sizeof(qty_str));
    money_to_string(cost_basis, cb_str, sizeof(cb_str));
    return asset_update_position_str(db_pool, user_id, id, nv_str, qty_str, cb_str);
}

int
mf_asset_repo_delete(csilk_db_pool_t* db_pool, int64_t user_id, int64_t id)
{
    if (!db_pool || id <= 0) {
        return -1;
    }
    return asset_delete(db_pool, user_id, id) ? 0 : -1;
}

int
mf_asset_repo_exists(csilk_db_pool_t* db_pool, int64_t user_id, int64_t id)
{
    if (!db_pool || id <= 0) {
        return 0;
    }
    return asset_exists(db_pool, user_id, id);
}

int
mf_asset_repo_get_category_type(
    csilk_db_pool_t* db_pool, int64_t user_id, int64_t category_id, char* out_type, size_t out_cap)
{
    if (!db_pool || !out_type || out_cap == 0) {
        return -1;
    }
    out_type[0] = '\0';
    char* atype = asset_get_category_type(db_pool, user_id, category_id);
    if (atype) {
        snprintf(out_type, out_cap, "%s", atype);
        free(atype);
        return 0;
    }
    return -1;
}

int
asset_count_transactions(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    (void)user_id;
    if (!pool || asset_id <= 0) {
        return 0;
    }
    csilk_json_t* tx_check = csilk_db_query_param_json_typed(
        pool,
        "SELECT COUNT(*) as cnt FROM transactions WHERE asset_id=?",
        (const csilk_db_param_t[]){db_param_i64(asset_id), csilk_db_params_end()});
    int64_t tx_cnt = 0;
    if (tx_check && csilk_json_array_size(tx_check) > 0) {
        tx_cnt = db_get_int(csilk_json_array_get(tx_check, 0), "cnt");
    }
    if (tx_check) {
        csilk_json_free(tx_check);
    }
    return (int)tx_cnt;
}

int64_t
asset_get_ledger_id(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return 0;
    }
    int64_t       asset_ledger = 0;
    csilk_json_t* lid_res = csilk_db_query_param_json_typed(
        pool,
        "SELECT ledger_id FROM assets WHERE id=? AND ("
        "(user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id=assets.ledger_id)) OR "
        "EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=assets.ledger_id AND _l.owner_id=?) OR "
        "EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id=assets.ledger_id AND "
        "_lm.user_id=?))",
        (const csilk_db_param_t[]){db_param_i64(asset_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    if (lid_res && csilk_json_array_size(lid_res) > 0) {
        asset_ledger = db_get_int(csilk_json_array_get(lid_res, 0), "ledger_id");
    }
    if (lid_res) {
        csilk_json_free(lid_res);
    }
    return asset_ledger;
}

csilk_json_t*
asset_list_values_with_type(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    char lid_str[32];
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        return csilk_db_query_param_json_typed(
            pool,
            "SELECT a.current_value, a.currency, c.asset_type FROM assets a "
            "JOIN categories c ON a.category_id=c.id "
            "WHERE a.ledger_id=? AND (EXISTS (SELECT 1 FROM ledger_members lm WHERE "
            "lm.ledger_id=a.ledger_id AND lm.user_id=?)) "
            "AND c.asset_type NOT IN ('loan','credit_card','other_liability') "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
            (const csilk_db_param_t[]){db_param_text(lid_str),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    }
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT a.current_value, a.currency, c.asset_type FROM assets a "
        "JOIN categories c ON a.category_id=c.id "
        "WHERE a.user_id=? AND c.asset_type NOT IN "
        "('loan','credit_card','other_liability') AND " MF_RBAC_ASSET_UNMASKED_SQL("a"),
        (const csilk_db_param_t[]){db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
}

int
asset_get_currency(csilk_db_pool_t* pool, int64_t asset_id, char* out_currency, size_t max_len)
{
    if (!pool || asset_id <= 0 || !out_currency || max_len == 0) {
        return -1;
    }
    csilk_json_t* ares = csilk_db_query_param_json_typed(
        pool,
        "SELECT currency FROM assets WHERE id=?",
        (const csilk_db_param_t[]){db_param_i64(asset_id), csilk_db_params_end()});
    int rc = -1;
    if (ares && csilk_json_array_size(ares) > 0) {
        const char* cur = csilk_json_get_string(csilk_json_array_get(ares, 0), "currency");
        if (cur && cur[0]) {
            snprintf(out_currency, max_len, "%s", cur);
            rc = 0;
        }
    }
    if (ares) {
        csilk_json_free(ares);
    }
    return rc;
}
