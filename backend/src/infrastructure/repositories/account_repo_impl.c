#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/sync_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* PG 布尔列统一经 CAST(archived AS INTEGER) 读取；写参用 '0'/'1' 文本双方言通用 */
static const char*
account_archived_literal(int archived)
{
    return archived ? "1" : "0";
}

csilk_json_t*
account_list_paged_since(csilk_db_pool_t* pool,
                         int64_t          user_id,
                         int64_t          ledger_id,
                         bool             include_archived,
                         int64_t          page,
                         int64_t          page_size,
                         const char*      updated_since,
                         int64_t*         total)
{
    csilk_db_pool_t* db_pool = pool;
    if (page < 1) {
        page = 1;
    }
    if (page_size < 1) {
        page_size = 20;
    }
    if (page_size > 500) {
        page_size = 500;
    }
    int64_t offset = (page - 1) * page_size;

    mf_sql_clause_t from_where;
    mf_sql_clause_init(&from_where);
    mf_sql_clause_append(
        &from_where,
        "FROM accounts ac "
        "JOIN ledgers l ON ac.ledger_id = l.id "
        "LEFT JOIN account_permissions ap ON ap.account_id = ac.id AND ap.user_id = ? "
        "WHERE ac.ledger_id = ? "
        "  AND ( "
        "      l.owner_id = ? "
        "      OR ( "
        "          EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id = ac.ledger_id AND "
        "lm.user_id = ?) "
        "          AND (ap.permission_level IS NULL OR ap.permission_level != 'none') "
        "      ) "
        "  )");
    mf_sql_clause_bind_i64(&from_where, user_id);
    mf_sql_clause_bind_i64(&from_where, ledger_id);
    mf_sql_clause_bind_i64(&from_where, user_id);
    mf_sql_clause_bind_i64(&from_where, user_id);
    if (!include_archived) {
        mf_sql_clause_append(&from_where, " AND NOT ac.archived");
    }
    mf_sync_append_updated_since_clause(
        &from_where, "COALESCE(ac.updated_at, ac.created_at)", updated_since);
    if (!mf_sql_clause_ok(&from_where)) {
        return NULL;
    }

    if (total) {
        char             cnt_buf[1280];
        mf_sql_builder_t cnt_qb;
        mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));
        mf_sql_append(&cnt_qb, "SELECT COUNT(*) AS cnt ");
        mf_sql_append_clause(&cnt_qb, &from_where);
        if (!mf_sql_ok(&cnt_qb)) {
            return NULL;
        }
        csilk_json_t* c_rows =
            csilk_db_query_param_json(db_pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
        *total = (c_rows && csilk_json_array_size(c_rows) > 0)
                     ? db_get_int(csilk_json_array_get(c_rows, 0), "cnt")
                     : 0;
        if (c_rows) {
            csilk_json_free(c_rows);
        }
    }

    char             sql_buf[2048];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql_buf, sizeof(sql_buf));
    mf_sql_append(
        &qb,
        "SELECT ac.id, ac.user_id, ac.ledger_id, ac.name, ac.institution, ac.account_no, "
        "ac.currency, ac.icon, ac.note, "
        "ac.sort_order, CAST(ac.archived AS INTEGER) AS archived, ac.created_at, ac.updated_at, "
        "(SELECT COUNT(*) FROM assets a WHERE a.account_id = ac.id) AS asset_count, "
        "(SELECT COALESCE(SUM(a.current_value), 0) FROM assets a WHERE a.account_id = ac.id) AS "
        "total_value, "
        "ap.permission_level, "
        "CAST(COALESCE(ap.mask_balance, 0) AS INTEGER) AS mask_balance, "
        "CAST(COALESCE(ap.mask_account_no, 0) AS INTEGER) AS mask_account_no ");
    mf_sql_append_clause(&qb, &from_where);
    mf_sql_append(&qb, " ORDER BY ac.sort_order, ac.id LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&qb, page_size);
    mf_sql_bind_i64(&qb, offset);
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }

    return csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
account_list_paged(csilk_db_pool_t* pool,
                   int64_t          user_id,
                   int64_t          ledger_id,
                   bool             include_archived,
                   int64_t          page,
                   int64_t          page_size,
                   int64_t*         total)
{
    return account_list_paged_since(
        pool, user_id, ledger_id, include_archived, page, page_size, NULL, total);
}

csilk_json_t*
account_list(csilk_db_pool_t* pool,
             int64_t          user_id,
             int64_t          ledger_id,
             bool             include_archived,
             int64_t*         total)
{
    return account_list_paged(pool, user_id, ledger_id, include_archived, 1, 500, total);
}

csilk_json_t*
account_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT ac.id, ac.user_id, ac.ledger_id, ac.name, ac.institution, ac.account_no, "
        "ac.currency, ac.icon, "
        "ac.note, ac.sort_order, CAST(ac.archived AS INTEGER) AS archived, ac.created_at, "
        "ac.updated_at, "
        "ap.permission_level, "
        "CAST(COALESCE(ap.mask_balance, 0) AS INTEGER) AS mask_balance, "
        "CAST(COALESCE(ap.mask_account_no, 0) AS INTEGER) AS mask_account_no "
        "FROM accounts ac "
        "JOIN ledgers l ON ac.ledger_id = l.id "
        "LEFT JOIN account_permissions ap ON ap.account_id = ac.id AND ap.user_id = ? "
        "WHERE ac.id = ? "
        "  AND ( "
        "      l.owner_id = ? "
        "      OR ( "
        "          EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id = ac.ledger_id AND "
        "lm.user_id = ?) "
        "          AND (ap.permission_level IS NULL OR ap.permission_level != 'none') "
        "      ) "
        "  )",
        (const csilk_db_param_t[]){db_param_i64(user_id),
                                   db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
}

int64_t
account_insert_key(csilk_db_pool_t* pool,
                   int64_t          user_id,
                   int64_t          ledger_id,
                   const char*      name,
                   const char*      institution,
                   const char*      account_no,
                   const char*      currency,
                   const char*      icon,
                   const char*      note,
                   int64_t          sort_order,
                   const char*      idempotency_key)
{
    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id                              },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = ledger_id                            },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = name ? name : ""                      },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = institution ? institution : "other"   },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = account_no ? account_no : ""          },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = currency ? currency : "CNY"           },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = icon ? icon : ""                      },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = note ? note : ""                      },
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = sort_order                           },
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = idempotency_key ? idempotency_key : ""},
        csilk_db_params_end(),
    };

    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO accounts "
        "(user_id, ledger_id, name, institution, account_no, currency, icon, note, sort_order, "
        "idempotency_key) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, NULLIF(?,'')) RETURNING id",
        params);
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
account_insert(csilk_db_pool_t* pool,
               int64_t          user_id,
               int64_t          ledger_id,
               const char*      name,
               const char*      institution,
               const char*      account_no,
               const char*      currency,
               const char*      icon,
               const char*      note,
               int64_t          sort_order)
{
    return account_insert_key(pool,
                              user_id,
                              ledger_id,
                              name,
                              institution,
                              account_no,
                              currency,
                              icon,
                              note,
                              sort_order,
                              NULL);
}

int
account_update(csilk_db_pool_t* pool,
               int64_t          user_id,
               int64_t          id,
               const char*      name,
               const char*      institution,
               const char*      account_no,
               const char*      currency,
               const char*      icon,
               const char*      note,
               int64_t          sort_order,
               int              has_sort_order,
               int              has_archived,
               int              archived)
{
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    bool has_set = false;
    mf_sql_append(&qb, "UPDATE accounts SET ");
    mf_sql_set_str(&qb, &has_set, "name", name ? name : "");
    mf_sql_set_str(&qb, &has_set, "institution", institution ? institution : "other");
    mf_sql_set_str(&qb, &has_set, "account_no", account_no ? account_no : "");
    mf_sql_set_str(&qb, &has_set, "currency", currency ? currency : "CNY");
    mf_sql_set_str(&qb, &has_set, "icon", icon ? icon : "");
    mf_sql_set_str(&qb, &has_set, "note", note ? note : "");
    mf_sql_set_raw(&qb, &has_set, "updated_at=CURRENT_TIMESTAMP");
    if (has_sort_order) {
        mf_sql_set_i64(&qb, &has_set, "sort_order", sort_order);
    }
    if (has_archived) {
        mf_sql_set_str(&qb, &has_set, "archived", account_archived_literal(archived));
    }
    mf_sql_append(&qb, " WHERE id=? AND " MF_LEDGER_ENTITY_WRITE_SQL("accounts") " RETURNING id");
    mf_sql_bind_i64(&qb, id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* res =
        csilk_db_query_param_json_typed(pool, mf_sql_str(&qb), mf_sql_typed_params(&qb));
    int ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : 1;
}

int
account_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM accounts WHERE id=? AND " MF_LEDGER_ENTITY_WRITE_SQL(
            "accounts") " RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(id),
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
account_count_assets(csilk_db_pool_t* pool, int64_t user_id, int64_t account_id, int64_t* out_count)
{
    (void)user_id;
    if (!pool || account_id <= 0 || !out_count) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT COUNT(*) AS cnt FROM assets WHERE account_id=?",
        (const csilk_db_param_t[]){db_param_i64(account_id), csilk_db_params_end()});
    *out_count = 0;
    if (res && csilk_json_array_size(res) > 0) {
        *out_count = db_get_int(csilk_json_array_get(res, 0), "cnt");
    }
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

int
account_has_transactions(csilk_db_pool_t* pool, int64_t user_id, int64_t account_id, int* out_flag)
{
    (void)user_id;
    if (!pool || account_id <= 0 || !out_flag) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT 1 AS hit FROM transactions "
        "WHERE asset_id IN (SELECT id FROM assets WHERE account_id=?) OR "
        "linked_asset_id IN (SELECT id FROM assets WHERE account_id=?) LIMIT 1",
        (const csilk_db_param_t[]){
            db_param_i64(account_id), db_param_i64(account_id), csilk_db_params_end()});
    *out_flag = (res && csilk_json_array_size(res) > 0) ? 1 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return 0;
}

int64_t
account_find_default(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "SELECT id FROM accounts WHERE user_id=? AND ledger_id=? AND "
        "name='默认账户' ORDER BY id LIMIT 1",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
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
account_create_default(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    int64_t id = account_find_default(pool, user_id, ledger_id);
    if (id > 0) {
        return id;
    }
    /* 撞 UNIQUE(user_id, ledger_id, name) 时幂等返回既有 id */
    id = account_insert(
        pool, user_id, ledger_id, "默认账户", "cash_wallet", NULL, "CNY", "ph:wallet", NULL, 0);
    if (id <= 0) {
        id = account_find_default(pool, user_id, ledger_id);
    }
    return id;
}

int
account_exists_name(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* name, int64_t exclude_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !name || !name[0]) {
        return 0;
    }

    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "SELECT id FROM accounts WHERE user_id=? AND ledger_id=? AND name=?");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_bind_i64(&qb, ledger_id);
    mf_sql_bind_str(&qb, name);
    if (exclude_id > 0) {
        mf_sql_append(&qb, " AND id<>?");
        mf_sql_bind_i64(&qb, exclude_id);
    }
    mf_sql_append(&qb, " LIMIT 1");
    if (!mf_sql_ok(&qb)) {
        return 0;
    }

    csilk_json_t* res = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           exists = (res && csilk_json_array_size(res) > 0) ? 1 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return exists;
}

csilk_json_t*
account_list_reconcile_assets(csilk_db_pool_t* pool,
                              int64_t          user_id,
                              int64_t          ledger_id,
                              int64_t          account_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || account_id <= 0) {
        return NULL;
    }
    const char* sql =
        "SELECT a.id, a.name, a.category_id, a.currency, COALESCE(a.symbol, '') AS symbol, "
        "CAST(a.current_value AS TEXT) AS current_value, "
        "COALESCE(c.asset_type, 'cash') AS asset_type, "
        "COALESCE(a.updated_at, '') AS updated_at "
        "FROM assets a "
        "LEFT JOIN categories c ON a.category_id = c.id "
        "WHERE a.account_id = ? "
        "AND " MF_LEDGER_SHARED_ACCESS_SQL("a") " "
                                                "AND " MF_RBAC_ASSET_VISIBLE_SQL(
                                                    "a") " "
                                                         "ORDER BY a.id ASC";
    const csilk_db_param_t params[] = {db_param_i64(account_id),
                                       db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()};
    return csilk_db_query_param_json_typed(pool, sql, params);
}
