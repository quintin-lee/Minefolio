#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/sync_repo_impl.h"
#include "domain/account/rules.h"
#include "core/financial/money.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* 将原始资产查询行格式化为脱敏安全的 JSON 数组，释放 raw_rows */
static csilk_json_t*
format_asset_rows(csilk_json_t* raw_rows, bool include_ledger_id)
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
        if (include_ledger_id) {
            csilk_json_add_int(item, "ledger_id", db_get_int(r, "ledger_id"));
        }
        csilk_json_add_int(item, "category_id", db_get_int(r, "category_id"));
        csilk_json_add_string(item, "name", csilk_json_get_string(r, "name"));

        int         mask_acc = db_get_int(r, "mask_account_no");
        const char* raw_acc = csilk_json_get_string(r, "account_no");
        if (mask_acc != 0) {
            char masked_buf[128] = {0};
            mf_account_rule_mask_account_no(raw_acc, masked_buf, sizeof(masked_buf));
            csilk_json_add_string(item, "account_no", masked_buf);
            csilk_json_add_bool(item, "is_account_no_masked", true);
        } else {
            csilk_json_add_string(item, "account_no", raw_acc);
            csilk_json_add_bool(item, "is_account_no_masked", false);
        }

        csilk_json_add_string(item, "symbol", csilk_json_get_string(r, "symbol"));
        csilk_json_add_string(item, "quote_source", csilk_json_get_string(r, "quote_source"));
        csilk_json_add_string(item, "last_sync_at", csilk_json_get_string(r, "last_sync_at"));

        int mask_bal = db_get_int(r, "mask_balance");
        if (mask_bal != 0) {
            csilk_json_add_number(item, "current_value", 0.0);
            csilk_json_add_number(item, "quantity", 0.0);
            csilk_json_add_number(item, "cost_basis", 0.0);
            csilk_json_add_number(item, "net_value", 0.0);
            csilk_json_add_bool(item, "is_balance_masked", true);
        } else {
            csilk_json_add_number(item, "current_value", db_get_num(r, "current_value"));
            csilk_json_add_number(item, "quantity", db_get_num(r, "quantity"));
            csilk_json_add_number(item, "cost_basis", db_get_num(r, "cost_basis"));
            csilk_json_add_number(item, "net_value", db_get_num(r, "net_value"));
            csilk_json_add_bool(item, "is_balance_masked", false);
        }

        csilk_json_add_string(item, "currency", csilk_json_get_string(r, "currency"));
        csilk_json_add_string(item, "note", csilk_json_get_string(r, "note"));
        csilk_json_add_string(item, "created_at", csilk_json_get_string(r, "created_at"));
        csilk_json_add_string(item, "updated_at", csilk_json_get_string(r, "updated_at"));
        const csilk_json_t* acct_v = csilk_json_get(r, "account_id");
        if (acct_v && !csilk_json_is_null(acct_v)) {
            csilk_json_add_int(item, "account_id", db_get_int(r, "account_id"));
        } else {
            csilk_json_add_null(item, "account_id");
        }
        csilk_json_add_string(item, "account_name", csilk_json_get_string(r, "account_name"));
        csilk_json_add_string(item, "institution", csilk_json_get_string(r, "institution"));
        csilk_json_add_string(item, "category_name", csilk_json_get_string(r, "category_name"));
        csilk_json_add_string(item, "asset_type", csilk_json_get_string(r, "asset_type"));
        csilk_json_add_string(item, "cost_method", csilk_json_get_string(r, "cost_method"));

        csilk_json_array_append(out, item);
    }
    csilk_json_free(raw_rows);
    return out;
}

/* --- SQL statements inlined from repositories/asset_repo.c --- */

csilk_json_t*
asset_list_filtered_since(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          int64_t          caller_user_id,
                          int64_t          ledger_id,
                          int64_t          page,
                          int64_t          page_size,
                          const char*      category_id,
                          const char*      asset_type,
                          int64_t          account_id,
                          const char*      updated_since,
                          int64_t*         total)
{
    int64_t ruid = (caller_user_id > 0) ? caller_user_id : user_id;
    int     has_cat = category_id && category_id[0];
    int     has_asset_type = asset_type && asset_type[0];
    int     has_acct = account_id > 0;

    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE ");
    if (ledger_id > 0) {
        mf_sql_clause_append(&where,
                             "a.ledger_id=? AND (EXISTS (SELECT 1 FROM ledger_members lm WHERE "
                             "lm.ledger_id=a.ledger_id AND lm.user_id=?))");
        mf_sql_clause_bind_i64(&where, ledger_id);
        mf_sql_clause_bind_i64(&where, ruid);
    } else {
        mf_sql_clause_append(&where, "a.user_id=?");
        mf_sql_clause_bind_i64(&where, user_id);
    }
    mf_sql_clause_append(&where, " AND " MF_RBAC_ASSET_VISIBLE_SQL("a"));
    mf_sql_clause_bind_i64(&where, ruid);
    mf_sql_clause_bind_i64(&where, ruid);

    if (has_cat) {
        mf_sql_clause_append(&where, " AND a.category_id=?");
        mf_sql_clause_bind_str(&where, category_id);
    }
    if (has_asset_type) {
        mf_sql_clause_append(&where,
                             " AND EXISTS (SELECT 1 FROM categories _ct WHERE _ct.id=a.category_id "
                             "AND _ct.asset_type=?)");
        mf_sql_clause_bind_str(&where, asset_type);
    }
    if (has_acct) {
        mf_sql_clause_append(&where, " AND a.account_id=?");
        mf_sql_clause_bind_i64(&where, account_id);
    }
    mf_sync_append_updated_since_clause(
        &where, "COALESCE(a.updated_at, a.created_at)", updated_since);
    if (!mf_sql_clause_ok(&where)) {
        return NULL;
    }

    char             cnt_buf[1536];
    mf_sql_builder_t cnt_qb;
    mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));
    mf_sql_append(&cnt_qb, "SELECT COUNT(*) AS cnt FROM assets a");
    mf_sql_append_clause(&cnt_qb, &where);

    char             sql_buf[2048];
    mf_sql_builder_t list_qb;
    mf_sql_init(&list_qb, sql_buf, sizeof(sql_buf));
    mf_sql_append(
        &list_qb,
        "SELECT a.id,a.ledger_id,a.category_id,a.name,a.account_no,a.symbol,a.quote_source,"
        "CAST(a.last_sync_at AS TEXT) as last_sync_at,"
        "a.current_value,a.currency,a.note,a.created_at,a.updated_at,"
        "a.account_id,ac.name as account_name,ac.institution,"
        "c.name as category_name,c.asset_type,"
        "a.quantity,a.cost_basis,a.net_value,a.cost_method," MF_RBAC_MASK_BALANCE_COL(
            "a") " AS mask_balance," MF_RBAC_MASK_ACCOUNT_NO_COL("a") " AS mask_account_no "
                                                                      "FROM assets a "
                                                                      "LEFT JOIN categories c "
                                                                      "ON a.category_id=c.id "
                                                                      "LEFT JOIN accounts ac ON "
                                                                      "a.account_id=ac.id");
    /* SELECT 中 2 个脱敏列共 4 个参数，均对调用方(caller)求值 */
    mf_sql_bind_i64(&list_qb, ruid);
    mf_sql_bind_i64(&list_qb, ruid);
    mf_sql_bind_i64(&list_qb, ruid);
    mf_sql_bind_i64(&list_qb, ruid);
    mf_sql_append_clause(&list_qb, &where);
    mf_sql_append(&list_qb, " ORDER BY c.name,a.name LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&list_qb, page_size);
    mf_sql_bind_i64(&list_qb, (page - 1) * page_size);

    if (!mf_sql_ok(&cnt_qb) || !mf_sql_ok(&list_qb)) {
        return NULL;
    }

    csilk_json_t* cnt_res =
        csilk_db_query_param_json(pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
    if (total) {
        *total = 0;
        if (cnt_res && csilk_json_array_size(cnt_res) > 0) {
            *total = db_get_int(csilk_json_array_get(cnt_res, 0), "cnt");
        }
    }
    if (cnt_res) {
        csilk_json_free(cnt_res);
    }
    csilk_json_t* raw_rows =
        csilk_db_query_param_json(pool, mf_sql_str(&list_qb), mf_sql_params(&list_qb));
    return raw_rows ? format_asset_rows(raw_rows, false) : NULL;
}

csilk_json_t*
asset_list_filtered(csilk_db_pool_t* pool,
                    int64_t          user_id,
                    int64_t          caller_user_id,
                    int64_t          ledger_id,
                    int64_t          page,
                    int64_t          page_size,
                    const char*      category_id,
                    const char*      asset_type,
                    int64_t          account_id,
                    int64_t*         total)
{
    return asset_list_filtered_since(pool,
                                     user_id,
                                     caller_user_id,
                                     ledger_id,
                                     page,
                                     page_size,
                                     category_id,
                                     asset_type,
                                     account_id,
                                     NULL,
                                     total);
}

csilk_json_t*
asset_list_since(csilk_db_pool_t* pool,
                 int64_t          user_id,
                 int64_t          caller_user_id,
                 int64_t          ledger_id,
                 int64_t          page,
                 int64_t          page_size,
                 const char*      category_id,
                 int64_t          account_id,
                 const char*      updated_since,
                 int64_t*         total)
{
    return asset_list_filtered_since(pool,
                                     user_id,
                                     caller_user_id,
                                     ledger_id,
                                     page,
                                     page_size,
                                     category_id,
                                     NULL,
                                     account_id,
                                     updated_since,
                                     total);
}

csilk_json_t*
asset_list(csilk_db_pool_t* pool,
           int64_t          user_id,
           int64_t          caller_user_id,
           int64_t          ledger_id,
           int64_t          page,
           int64_t          page_size,
           const char*      category_id,
           int64_t          account_id,
           int64_t*         total)
{
    return asset_list_filtered(pool,
                               user_id,
                               caller_user_id,
                               ledger_id,
                               page,
                               page_size,
                               category_id,
                               NULL,
                               account_id,
                               total);
}

csilk_json_t*
asset_get_raw(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT "
        "a.id,a.ledger_id,a.category_id,a.name,a.account_no,a.symbol,a.quote_source,CAST(a.last_"
        "sync_at AS "
        "TEXT) as last_sync_at,"
        "CAST(a.current_value AS TEXT) AS current_value,a.currency,a.note,a.created_at,a."
        "updated_at,a.account_id,ac.name AS account_name,ac.institution,"
        "c.name as category_name,c.asset_type,CAST(a.quantity AS TEXT) AS quantity,"
        "CAST(a.cost_basis AS TEXT) AS cost_basis,CAST(a.net_value AS TEXT) AS net_value,"
        "a.cost_method "
        "FROM "
        "assets a LEFT JOIN categories c ON a.category_id=c.id "
        "LEFT JOIN accounts ac ON a.account_id=ac.id WHERE a.id=? AND ("
        "(a.user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id=a.ledger_id)) OR "
        "EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=a.ledger_id AND _l.owner_id=?) OR "
        "EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id=a.ledger_id AND "
        "_lm.user_id=?))",
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
}

csilk_json_t*
asset_get(csilk_db_pool_t* pool, int64_t user_id, int64_t caller_user_id, int64_t id)
{
    char uid[32], caller_uid[32];
    snprintf(uid, sizeof(uid), "%lld", (long long)user_id);
    snprintf(caller_uid, sizeof(caller_uid), "%lld", (long long)caller_user_id);
    const char* ruid = (caller_user_id > 0) ? caller_uid : uid;

    csilk_json_t* rows = csilk_db_query_param_json_typed(
        pool,
        "SELECT "
        "a.id,a.ledger_id,a.category_id,a.name,a.account_no,a.symbol,a.quote_source,CAST(a.last_"
        "sync_at AS TEXT) as last_sync_at,"
        "a.current_value,a.currency,a.note,a.created_at,a.updated_at,a.account_id,ac.name AS "
        "account_name,ac.institution,"
        "c.name as "
        "category_name,c.asset_type,a.quantity,a.cost_basis,a.net_value,a.cost_"
        "method," MF_RBAC_MASK_BALANCE_COL("a") " AS mask_balance," MF_RBAC_MASK_ACCOUNT_NO_COL(
            "a") " AS mask_account_no "
                 "FROM assets a "
                 "LEFT JOIN categories c ON a.category_id=c.id "
                 "LEFT JOIN accounts ac ON a.account_id=ac.id "
                 "WHERE a.id=? AND ( "
                 "  (a.user_id=? AND NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE "
                 "_l0.id=a.ledger_id)) OR "
                 "  EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=a.ledger_id AND _l.owner_id=?) OR "
                 "  EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=a.ledger_id AND "
                 "lm.user_id=?) "
                 ") AND " MF_RBAC_ASSET_VISIBLE_SQL("a"),
        (const csilk_db_param_t[]){db_param_text(ruid),
                                   db_param_text(ruid),
                                   db_param_text(ruid),
                                   db_param_text(ruid),
                                   db_param_i64(id),
                                   db_param_text(uid),
                                   db_param_text(ruid),
                                   db_param_text(ruid),
                                   db_param_text(ruid),
                                   db_param_text(ruid),
                                   csilk_db_params_end()});
    return rows ? format_asset_rows(rows, true) : NULL;
}

int64_t
asset_insert_str_key(csilk_db_pool_t* pool,
                     int64_t          user_id,
                     int64_t          category_id,
                     int64_t          account_id,
                     const char*      name,
                     const char*      account_no,
                     const char*      current_value_str,
                     const char*      currency,
                     const char*      note,
                     const char*      quantity_str,
                     const char*      cost_basis_str,
                     const char*      net_value_str,
                     const char*      symbol,
                     const char*      quote_source,
                     const char*      cost_method,
                     const char*      idempotency_key)
{
    const char* val = (current_value_str && current_value_str[0]) ? current_value_str : "0";
    const char* qty = (quantity_str && quantity_str[0]) ? quantity_str : "0";
    const char* cb = (cost_basis_str && cost_basis_str[0]) ? cost_basis_str : "0";
    const char* nv = (net_value_str && net_value_str[0]) ? net_value_str : "0";
    const char* method = (cost_method && cost_method[0]) ? cost_method : "weighted_average";

    /* account_id > 0：真实账户；account_id <= 0 时写 NULL（避免 FK RESTRICT 违规） */
    char             ins_sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, ins_sql, sizeof(ins_sql));
    mf_sql_append(&qb,
                  "INSERT INTO assets "
                  "(user_id,category_id,name,account_no,current_value,currency,note,quantity,cost_"
                  "basis,net_value,symbol,quote_source,cost_method,idempotency_key,ledger_id,"
                  "account_id) VALUES "
                  "(?,?,?,?,?,?,?,?,?,?,?,?,?,NULLIF(?,''),COALESCE(");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, category_id);
    mf_sql_bind_str(&qb, name);
    mf_sql_bind_str(&qb, account_no ? account_no : "");
    mf_sql_bind_str(&qb, val);
    mf_sql_bind_str(&qb, currency ? currency : "CNY");
    mf_sql_bind_str(&qb, note ? note : "");
    mf_sql_bind_str(&qb, qty);
    mf_sql_bind_str(&qb, cb);
    mf_sql_bind_str(&qb, nv);
    mf_sql_bind_str(&qb, symbol ? symbol : "");
    mf_sql_bind_str(&qb, quote_source ? quote_source : "");
    mf_sql_bind_str(&qb, method);
    mf_sql_bind_str(&qb, idempotency_key ? idempotency_key : "");
    if (account_id > 0) {
        mf_sql_append(&qb, "(SELECT ledger_id FROM accounts WHERE id=?), ");
        mf_sql_bind_i64(&qb, account_id);
    }
    mf_sql_append(&qb,
                  "(SELECT ledger_id FROM categories WHERE id=?), (SELECT id FROM ledgers "
                  "WHERE owner_id=? AND is_default=1)),");
    mf_sql_bind_i64(&qb, category_id);
    mf_sql_bind_i64(&qb, user_id);
    if (account_id > 0) {
        mf_sql_append(&qb, "?");
        mf_sql_bind_i64(&qb, account_id);
    } else {
        mf_sql_append(&qb, "NULL");
    }
    mf_sql_append(&qb, ") RETURNING id");
    if (!mf_sql_ok(&qb)) {
        return 0;
    }

    csilk_json_t* res =
        csilk_db_query_param_json_typed(pool, mf_sql_str(&qb), mf_sql_typed_params(&qb));
    int64_t id = 0;
    if (res && csilk_json_array_size(res) > 0) {
        id = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }

    /* Record initial balance baseline into asset_balance_logs */
    decimal_t val_dec = decimal_zero();
    if (id > 0 && decimal_from_string(val, &val_dec) == DECIMAL_OK && !decimal_is_zero(val_dec)) {
        const csilk_db_param_t log_params[] = {
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = id              },
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id         },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = val              },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = val              },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = "init"           },
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = 0               },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = "Initial balance"},
            csilk_db_params_end(),
        };
        csilk_json_t* log_res = csilk_db_query_param_json_typed(
            pool,
            "INSERT INTO asset_balance_logs (asset_id, user_id, delta, "
            "balance_after, source_type, source_id, note) "
            "VALUES (?, ?, ?, ?, ?, ?, ?)",
            log_params);
        if (log_res) {
            csilk_json_free(log_res);
        }
    }

    return id;
}

int64_t
asset_insert_str(csilk_db_pool_t* pool,
                 int64_t          user_id,
                 int64_t          category_id,
                 int64_t          account_id,
                 const char*      name,
                 const char*      account_no,
                 const char*      current_value_str,
                 const char*      currency,
                 const char*      note,
                 const char*      quantity_str,
                 const char*      cost_basis_str,
                 const char*      net_value_str,
                 const char*      symbol,
                 const char*      quote_source,
                 const char*      cost_method)
{
    return asset_insert_str_key(pool,
                                user_id,
                                category_id,
                                account_id,
                                name,
                                account_no,
                                current_value_str,
                                currency,
                                note,
                                quantity_str,
                                cost_basis_str,
                                net_value_str,
                                symbol,
                                quote_source,
                                cost_method,
                                NULL);
}

int
asset_update_basic_str(csilk_db_pool_t* pool,
                       int64_t          user_id,
                       int64_t          id,
                       const char*      name,
                       const char*      account_no,
                       const char*      current_value_str,
                       const char*      currency,
                       const char*      note,
                       const char*      symbol,
                       const char*      quote_source)
{
    char val[64];

    /* Fetch previous balance before update to detect manual balance adjustments */
    const char*            eff_cur_s = (currency && currency[0]) ? currency : "CNY";
    currency_t             cur_t = currency_from_str(eff_cur_s);
    money_t                prev_val_m = money_zero(cur_t);
    const csilk_db_param_t prev_params[] = {
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = id     },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id},
        csilk_db_params_end(),
    };
    csilk_json_t* prev_row = csilk_db_query_param_json_typed(
        pool,
        "SELECT CAST(current_value AS TEXT) AS current_value, currency "
        "FROM assets WHERE id=? AND " MF_LEDGER_ENTITY_WRITE_SQL("assets"),
        prev_params);
    if (prev_row && csilk_json_array_size(prev_row) > 0) {
        const csilk_json_t* pr = csilk_json_array_get(prev_row, 0);
        const char*         pcur_s = csilk_json_get_string(pr, "currency");
        currency_t          pcur_t = currency_from_str((pcur_s && pcur_s[0]) ? pcur_s : eff_cur_s);
        prev_val_m = db_get_money(pr, "current_value", pcur_t);
        prev_val_m.currency = cur_t;
    }
    if (prev_row) {
        csilk_json_free(prev_row);
    }

    money_t new_val_m = money_zero(cur_t);
    if (current_value_str && current_value_str[0]) {
        money_from_string(current_value_str, cur_t, &new_val_m);
    }
    money_to_string(new_val_m, val, sizeof(val));

    const csilk_db_param_t upd_params[] = {
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = name ? name : ""                },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = account_no ? account_no : ""    },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = val                             },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = currency ? currency : "CNY"     },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = note ? note : ""                },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = symbol ? symbol : ""            },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = quote_source ? quote_source : ""},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = id                             },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id                        },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id                        },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id                        },
        csilk_db_params_end(),
    };
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "UPDATE assets SET "
        "name=?,account_no=?,current_value=?,currency=?,note=?,symbol=?,"
        "quote_source=?,updated_at=CURRENT_TIMESTAMP WHERE id=? AND " MF_LEDGER_ENTITY_WRITE_SQL(
            "assets") " RETURNING id",
        upd_params);
    int ok = res ? csilk_json_array_size(res) > 0 : 0;
    if (res) {
        csilk_json_free(res);
    }

    /* Record manual balance delta adjustment if value changed */
    money_t delta_m = money_zero(cur_t);
    if (ok && money_sub(new_val_m, prev_val_m, &delta_m) == DECIMAL_OK && !money_is_zero(delta_m)) {
        char delta_str[64];
        money_to_string(delta_m, delta_str, sizeof(delta_str));
        const csilk_db_param_t adj_params[] = {
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = id                },
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id           },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = delta_str          },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = val                },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = "adjustment"       },
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = 0                 },
            {.kind = CSILK_DB_PARAM_TEXT,  .text_val = "Manual adjustment"},
            csilk_db_params_end(),
        };
        csilk_json_t* adj_res = csilk_db_query_param_json_typed(
            pool,
            "INSERT INTO asset_balance_logs (asset_id, user_id, delta, "
            "balance_after, source_type, source_id, note) "
            "VALUES (?, ?, ?, ?, ?, ?, ?)",
            adj_params);
        if (adj_res) {
            csilk_json_free(adj_res);
        }
    }

    return ok;
}

int
asset_update_basic(csilk_db_pool_t* pool,
                   int64_t          user_id,
                   int64_t          id,
                   const char*      name,
                   const char*      account_no,
                   double           current_value,
                   const char*      currency,
                   const char*      note,
                   const char*      symbol,
                   const char*      quote_source)
{
    char val[64];
    snprintf(val, sizeof(val), "%.8f", current_value);
    return asset_update_basic_str(
        pool, user_id, id, name, account_no, val, currency, note, symbol, quote_source);
}

int
asset_update_account(csilk_db_pool_t* pool, int64_t user_id, int64_t id, int64_t account_id)
{
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    if (account_id > 0) {
        mf_sql_append(&qb,
                      "UPDATE assets SET account_id=?, ledger_id=COALESCE((SELECT ledger_id FROM "
                      "accounts WHERE id=?), ledger_id), updated_at=CURRENT_TIMESTAMP WHERE id=? "
                      "AND " MF_LEDGER_ENTITY_WRITE_SQL("assets") " RETURNING id");
        mf_sql_bind_i64(&qb, account_id);
        mf_sql_bind_i64(&qb, account_id);
    } else {
        mf_sql_append(&qb,
                      "UPDATE assets SET account_id=NULL, updated_at=CURRENT_TIMESTAMP WHERE id=? "
                      "AND " MF_LEDGER_ENTITY_WRITE_SQL("assets") " RETURNING id");
    }
    mf_sql_bind_i64(&qb, id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : 1;
}

int
asset_update_cost_method(csilk_db_pool_t* pool,
                         int64_t          user_id,
                         int64_t          id,
                         const char*      cost_method)
{
    const char* method = (cost_method && cost_method[0]) ? cost_method : "weighted_average";

    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "UPDATE assets SET cost_method=?, updated_at=CURRENT_TIMESTAMP "
        "WHERE id=? AND " MF_LEDGER_ENTITY_WRITE_SQL("assets") " RETURNING id",
        (const csilk_db_param_t[]){db_param_text(method),
                                   db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    int ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : 1;
}

int
asset_update_market_quote(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          int64_t          asset_id,
                          double           new_net_value)
{
    char val[64];
    snprintf(val, sizeof(val), "%.8f", new_net_value);
    csilk_json_t* res = NULL;
    if (user_id > 0) {
        res = csilk_db_query_param_json_typed(
            pool,
            "UPDATE assets SET "
            "net_value = ?, "
            "current_value = CASE WHEN quantity > 0 THEN ROUND(quantity * ?, 2) ELSE current_value "
            "END, "
            "last_sync_at = CURRENT_TIMESTAMP, "
            "updated_at = CURRENT_TIMESTAMP "
            "WHERE id = ? AND user_id = ? RETURNING id",
            (const csilk_db_param_t[]){db_param_text(val),
                                       db_param_text(val),
                                       db_param_i64(asset_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    } else {
        res = csilk_db_query_param_json_typed(
            pool,
            "UPDATE assets SET "
            "net_value = ?, "
            "current_value = CASE WHEN quantity > 0 THEN ROUND(quantity * ?, 2) ELSE current_value "
            "END, "
            "last_sync_at = CURRENT_TIMESTAMP, "
            "updated_at = CURRENT_TIMESTAMP "
            "WHERE id = ? RETURNING id",
            (const csilk_db_param_t[]){db_param_text(val),
                                       db_param_text(val),
                                       db_param_i64(asset_id),
                                       csilk_db_params_end()});
    }
    int updated = res ? (int)csilk_json_array_size(res) : 0;
    if (res) {
        csilk_json_free(res);
    }
    return updated;
}

csilk_json_t*
asset_list_for_sync(csilk_db_pool_t* pool, int64_t user_id)
{
    if (user_id > 0) {
        return csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, category_id, name, symbol, quote_source, "
            "COALESCE(CAST(net_value AS TEXT), '0') as net_value, "
            "COALESCE(CAST(quantity AS TEXT), '0') as quantity, "
            "currency, cost_method "
            "FROM assets WHERE user_id=? AND symbol IS NOT NULL AND symbol != ''",
            (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    } else {
        return csilk_db_query_json(pool,
                                   "SELECT id, user_id, category_id, name, symbol, quote_source, "
                                   "COALESCE(CAST(net_value AS TEXT), '0') as net_value, "
                                   "COALESCE(CAST(quantity AS TEXT), '0') as quantity, "
                                   "currency, cost_method "
                                   "FROM assets WHERE symbol IS NOT NULL AND symbol != ''");
    }
}

csilk_json_t*
asset_list_for_backfill(csilk_db_pool_t* pool, int64_t user_id)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT a.id, a.user_id, a.category_id, a.name, a.symbol, a.quote_source, "
        "COALESCE(CAST(a.net_value AS TEXT), '0') as net_value, "
        "COALESCE(CAST(a.quantity AS TEXT), '0') as quantity, "
        "a.currency, a.cost_method "
        "FROM assets a "
        "LEFT JOIN categories c ON a.category_id = c.id "
        "WHERE a.user_id = ? "
        "AND ((a.symbol IS NOT NULL AND a.symbol != '') "
        "OR c.asset_type IN ('stock', 'fund', 'bond', 'crypto')) "
        "ORDER BY a.id ASC",
        (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
}
