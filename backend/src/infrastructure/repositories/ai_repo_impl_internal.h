#pragma once
#include "common/pool_fwd.h"

csilk_json_t*
mf_ai_repo_asset_list_ledger(csilk_db_pool_t*       pool,
                             int64_t     user_id,
                             int64_t     ledger_id,
                             int64_t     page,
                             int64_t     page_size,
                             const char* type,
                             int64_t*    total)
{
    return asset_list_filtered(
        pool, user_id, 0, ledger_id, page, page_size, NULL, type, 0, total);
}

csilk_json_t*
mf_ai_repo_asset_list(
    csilk_db_pool_t* pool, int64_t user_id, int64_t page, int64_t page_size, const char* type, int64_t* total)
{
    return mf_ai_repo_asset_list_ledger(pool, user_id, 0, page, page_size, type, total);
}

csilk_json_t*
mf_ai_repo_asset_get_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    csilk_json_t* rows = asset_get(pool, user_id, 0, id);
    if (ledger_id > 0 && rows && csilk_json_is_array(rows) && csilk_json_array_size(rows) > 0) {
        int64_t row_lid = db_get_int(csilk_json_array_get(rows, 0), "ledger_id");
        if (row_lid > 0 && row_lid != ledger_id) {
            csilk_json_free(rows);
            return csilk_json_array();
        }
    }
    return rows;
}

csilk_json_t*
mf_ai_repo_asset_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id)
{
    return asset_get(pool, user_id, 0, id);
}

csilk_json_t*
mf_ai_repo_price_history_list(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, int64_t limit)
{
    return mf_market_repo_price_history_list(pool, user_id, asset_id, limit);
}

csilk_json_t*
mf_ai_repo_daily_expense_list_ledger(csilk_db_pool_t*       pool,
                                     int64_t     user_id,
                                     int64_t     ledger_id,
                                     int64_t     page,
                                     int64_t     page_size,
                                     const char* date_from,
                                     const char* date_to,
                                     int64_t     category_id,
                                     const char* expense_type,
                                     int64_t*    total)
{
    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    if (ledger_id > 0) {
        mf_sql_clause_append(&where,
                             " WHERE " MF_LEDGER_SHARED_ACCESS_SQL("de") " AND "
                                 MF_RBAC_ASSET_VISIBLE_SQL("a"));
        mf_sql_clause_bind_i64(&where, ledger_id);
        mf_sql_clause_bind_i64(&where, user_id);
        mf_sql_clause_bind_i64(&where, user_id);
        mf_sql_clause_bind_i64(&where, user_id);
        mf_sql_clause_bind_i64(&where, user_id);
        mf_sql_clause_bind_i64(&where, user_id);
    } else {
        mf_sql_clause_append(&where, " WHERE de.user_id=? AND " MF_RBAC_ASSET_VISIBLE_SQL("a"));
        mf_sql_clause_bind_i64(&where, user_id);
        mf_sql_clause_bind_i64(&where, user_id);
        mf_sql_clause_bind_i64(&where, user_id);
    }

    if (category_id > 0) {
        mf_sql_clause_append(&where, " AND de.category_id=?");
        mf_sql_clause_bind_i64(&where, category_id);
    }
    if (date_from && date_from[0]) {
        mf_sql_clause_append(&where, " AND de.expense_date >= ?");
        mf_sql_clause_bind_str(&where, date_from);
    }
    if (expense_type &&
        (strcmp(expense_type, "expense") == 0 || strcmp(expense_type, "income") == 0)) {
        mf_sql_clause_append(&where, " AND de.expense_type=?");
        mf_sql_clause_bind_str(&where, expense_type);
    }
    if (date_to && date_to[0]) {
        mf_sql_clause_append(&where, " AND de.expense_date <= ?");
        mf_sql_clause_bind_end_of_day(&where, date_to);
    }
    if (!mf_sql_clause_ok(&where)) {
        return NULL;
    }

    char             cnt_buf[1536], list_buf[2560];
    mf_sql_builder_t cnt_qb, list_qb;
    mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));
    mf_sql_init(&list_qb, list_buf, sizeof(list_buf));

    mf_sql_append(&cnt_qb,
                  "SELECT COUNT(*) AS cnt FROM daily_expenses de "
                  "LEFT JOIN assets a ON de.asset_id=a.id");
    mf_sql_append_clause(&cnt_qb, &where);

    mf_sql_appendf(
        &list_qb,
        "SELECT de.id,de.user_id,de.category_id,de.asset_id,de.expense_type,de.amount,"
        "de.currency,de.expense_date,de.note,de.created_at,de.updated_at,"
        "c.name as category_name,a.name as asset_name,"
        "(SELECT %s "
        "FROM expense_tags et JOIN tags t ON et.tag_id=t.id WHERE et.expense_id=de.id) as "
        "tags," MF_RBAC_MASK_BALANCE_COL(
            "a") " AS mask_balance "
                 "FROM daily_expenses de LEFT JOIN categories c ON de.category_id=c.id "
                 "LEFT JOIN assets a ON de.asset_id=a.id",
        db_is_postgres()
            ? "COALESCE(json_agg(json_build_object('id',t.id,'name',t.name,'color',t.color)),'[]')"
            : "json_group_array(json_object('id',t.id,'name',t.name,'color',t.color))");
    mf_sql_bind_i64(&list_qb, user_id);
    mf_sql_bind_i64(&list_qb, user_id);
    mf_sql_append_clause(&list_qb, &where);
    mf_sql_append(&list_qb, " ORDER BY de.expense_date DESC, de.id DESC LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&list_qb, page_size);
    mf_sql_bind_i64(&list_qb, (page - 1) * page_size);

    if (!mf_sql_ok(&cnt_qb) || !mf_sql_ok(&list_qb)) {
        return NULL;
    }

    csilk_json_t* cnt_res = csilk_db_query_param_json(
        pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
    if (total) {
        *total = 0;
        if (cnt_res && csilk_json_array_size(cnt_res) > 0) {
            *total = db_get_int(csilk_json_array_get(cnt_res, 0), "cnt");
        }
    }
    if (cnt_res) {
        csilk_json_free(cnt_res);
    }

    csilk_json_t* res = csilk_db_query_param_json(
        pool, mf_sql_str(&list_qb), mf_sql_params(&list_qb));
    return res ? mf_format_expense_rows_with_tags(res) : NULL;
}

csilk_json_t*
mf_ai_repo_daily_expense_list(csilk_db_pool_t*       pool,
                              int64_t     user_id,
                              int64_t     page,
                              int64_t     page_size,
                              const char* date_from,
                              const char* date_to,
                              int64_t     category_id,
                              const char* expense_type,
                              int64_t*    total)
{
    return mf_ai_repo_daily_expense_list_ledger(
        pool, user_id, 0, page, page_size, date_from, date_to, category_id, expense_type, total);
}
