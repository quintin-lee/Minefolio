/** @file daily_expense_repo_impl.c @brief Daily expense repository with inlined SQL
 *  注意：tags/嵌套列在 DB层永远是字符串标量，必须 csilk_json_parse一次（见 db.c:122）
 */

#include "infrastructure/repositories/daily_expense_repo_impl.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include "infrastructure/repositories/sync_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <string.h>

int
mf_daily_expense_repo_list_since(csilk_db_pool_t* db_pool,
                                 int64_t          user_id,
                                 int64_t          ledger_id,
                                 int64_t          page,
                                 int64_t          page_size,
                                 const char*      expense_type,
                                 const char*      category_id,
                                 const char*      tag_ids,
                                 const char*      start_date,
                                 const char*      end_date,
                                 const char*      updated_since,
                                 csilk_json_t**   out_json,
                                 int64_t*         out_total)
{
    csilk_db_pool_t* pool = db_pool;
    int              has_ledger = (ledger_id > 0);

    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE ");
    if (has_ledger) {
        mf_sql_clause_append(
            &where,
            "de.ledger_id=? AND (de.user_id=? OR EXISTS (SELECT 1 FROM ledgers _l "
            "WHERE _l.id=de.ledger_id AND _l.owner_id=?) OR EXISTS (SELECT 1 FROM "
            "ledger_members lm WHERE lm.ledger_id=de.ledger_id AND lm.user_id=?))");
        mf_sql_clause_bind_i64(&where, ledger_id);
        mf_sql_clause_bind_i64(&where, user_id);
        mf_sql_clause_bind_i64(&where, user_id);
        mf_sql_clause_bind_i64(&where, user_id);
    } else {
        mf_sql_clause_append(&where, "de.user_id=?");
        mf_sql_clause_bind_i64(&where, user_id);
    }
    mf_sql_clause_append(&where, " AND " MF_RBAC_ASSET_VISIBLE_SQL("a"));
    mf_sql_clause_bind_i64(&where, user_id);
    mf_sql_clause_bind_i64(&where, user_id);

    if (expense_type && expense_type[0]) {
        mf_sql_clause_append(&where, " AND de.expense_type=?");
        mf_sql_clause_bind_str(&where, expense_type);
    }
    if (category_id && category_id[0]) {
        mf_sql_clause_append(&where, " AND de.category_id=?");
        mf_sql_clause_bind_str(&where, category_id);
    }
    if (tag_ids && tag_ids[0]) {
        char        parsed_tags[16][24];
        const char* tag_ptrs[16];
        int         parsed_tag_cnt = 0;
        const char* p = tag_ids;
        while (*p && parsed_tag_cnt < 16) {
            while (*p == ',' || *p == ' ' || *p == '\t') {
                p++;
            }
            if (!*p) {
                break;
            }
            const char* start = p;
            bool        all_digits = true;
            while (*p && *p != ',') {
                if (*p < '0' || *p > '9') {
                    all_digits = false;
                }
                p++;
            }
            size_t len = (size_t)(p - start);
            if (all_digits && len > 0 && len < sizeof(parsed_tags[0])) {
                memcpy(parsed_tags[parsed_tag_cnt], start, len);
                parsed_tags[parsed_tag_cnt][len] = '\0';
                tag_ptrs[parsed_tag_cnt] = parsed_tags[parsed_tag_cnt];
                parsed_tag_cnt++;
            }
        }
        if (parsed_tag_cnt > 0) {
            mf_sql_clause_append(
                &where,
                " AND EXISTS (SELECT 1 FROM expense_tags et2 WHERE et2.expense_id=de.id AND "
                "et2.tag_id IN ");
            mf_sql_clause_append_in_str(&where, tag_ptrs, parsed_tag_cnt);
            mf_sql_clause_append(&where, ")");
        }
    }
    if (start_date && start_date[0]) {
        mf_sql_clause_append(&where, " AND de.expense_date >= ?");
        mf_sql_clause_bind_str(&where, start_date);
    }
    if (end_date && end_date[0]) {
        mf_sql_clause_append(&where, " AND de.expense_date <= ?");
        mf_sql_clause_bind_end_of_day(&where, end_date);
    }
    mf_sync_append_updated_since_clause(
        &where, "COALESCE(de.updated_at, de.created_at)", updated_since);
    if (!mf_sql_clause_ok(&where)) {
        return -1;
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
        "SELECT de.id,de.user_id,u.username as "
        "operator_username,de.category_id,de.asset_id,de.expense_type,de.amount,"
        "de.currency,de.expense_date,de.note,de.created_at,de.updated_at,"
        "c.name as category_name,a.name as asset_name,"
        "(SELECT %s "
        "FROM expense_tags et JOIN tags t ON et.tag_id=t.id WHERE et.expense_id=de.id) as "
        "tags," MF_RBAC_MASK_BALANCE_COL("a") " AS mask_balance "
                                              "FROM daily_expenses de "
                                              "LEFT JOIN users u ON de.user_id=u.id "
                                              "LEFT JOIN categories c ON de.category_id=c.id "
                                              "LEFT JOIN assets a ON de.asset_id=a.id",
        db_is_postgres()
            ? "COALESCE(json_agg(json_build_object('id',t.id,'name',t.name,'color',t.color)),'[]')"
            : "json_group_array(json_object('id',t.id,'name',t.name,'color',t.color))");
    /* SELECT 中脱敏列 MF_RBAC_MASK_BALANCE_COL("a") 绑定 2 个 user_id */
    mf_sql_bind_i64(&list_qb, user_id);
    mf_sql_bind_i64(&list_qb, user_id);
    mf_sql_append_clause(&list_qb, &where);
    mf_sql_append(&list_qb, " ORDER BY de.expense_date DESC, de.id DESC LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&list_qb, page_size);
    mf_sql_bind_i64(&list_qb, (page - 1) * page_size);

    if (!mf_sql_ok(&cnt_qb) || !mf_sql_ok(&list_qb)) {
        return -1;
    }

    csilk_json_t* cnt_res =
        csilk_db_query_param_json(pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
    if (out_total) {
        *out_total = 0;
        if (cnt_res && csilk_json_array_size(cnt_res) > 0) {
            *out_total = db_get_int(csilk_json_array_get(cnt_res, 0), "cnt");
        }
    }
    if (cnt_res) {
        csilk_json_free(cnt_res);
    }

    csilk_json_t* raw_res =
        csilk_db_query_param_json(pool, mf_sql_str(&list_qb), mf_sql_params(&list_qb));
    *out_json = raw_res ? mf_format_expense_rows_with_tags(raw_res) : NULL;
    return *out_json ? 0 : -1;
}

int
mf_daily_expense_repo_list(csilk_db_pool_t* db_pool,
                           int64_t          user_id,
                           int64_t          ledger_id,
                           int64_t          page,
                           int64_t          page_size,
                           const char*      expense_type,
                           const char*      category_id,
                           const char*      tag_ids,
                           const char*      start_date,
                           const char*      end_date,
                           csilk_json_t**   out_json,
                           int64_t*         out_total)
{
    return mf_daily_expense_repo_list_since(db_pool,
                                            user_id,
                                            ledger_id,
                                            page,
                                            page_size,
                                            expense_type,
                                            category_id,
                                            tag_ids,
                                            start_date,
                                            end_date,
                                            NULL,
                                            out_json,
                                            out_total);
}

/**
 * @brief 将日常收支行结果中的 tags 字段从 DB 字符串标量反序列化为真实的 JSON Array
 *
 * @note 背景契约：根据 csilk_db_query_json_locked (deps/csilk/src/drivers/db/db.c:122) 约定，驱动层将所有列值作为
 *       csilk_json_string 标量输出，因此 DB 中存储的 JSON 文本列不会被自动解析。
 *       前端与 API 契约（test_daily_expense_tags_array_contract）严格要求 tags 必须是
 *       真正的 JSON Array 类型，因此本函数必须对 tags 字段显式执行 csilk_json_parse。
 */
csilk_json_t*
mf_format_expense_rows_with_tags(csilk_json_t* raw_rows)
{
    if (!raw_rows || !csilk_json_is_array(raw_rows)) {
        return raw_rows;
    }
    size_t        count = csilk_json_array_size(raw_rows);
    csilk_json_t* out_arr = csilk_json_array();
    if (!out_arr) {
        return raw_rows;
    }
    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* r = csilk_json_array_get(raw_rows, i);
        if (!r || !csilk_json_is_object(r)) {
            continue;
        }
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_int(item, "id", db_get_int(r, "id"));
        csilk_json_add_int(item, "user_id", db_get_int(r, "user_id"));
        csilk_json_add_int(item, "category_id", db_get_int(r, "category_id"));
        csilk_json_add_int(item, "asset_id", db_get_int(r, "asset_id"));
        csilk_json_add_string(item, "expense_type", csilk_json_get_string(r, "expense_type"));
        if (db_get_int(r, "mask_balance") != 0) {
            csilk_json_add_number(item, "amount", 0.0);
            csilk_json_add_bool(item, "is_balance_masked", true);
        } else {
            csilk_json_add_number(item, "amount", db_get_num(r, "amount"));
            csilk_json_add_bool(item, "is_balance_masked", false);
        }
        csilk_json_add_string(item, "currency", csilk_json_get_string(r, "currency"));
        csilk_json_add_string(item, "expense_date", csilk_json_get_string(r, "expense_date"));
        csilk_json_add_string(item, "note", csilk_json_get_string(r, "note"));
        csilk_json_add_string(item, "created_at", csilk_json_get_string(r, "created_at"));
        csilk_json_add_string(item, "updated_at", csilk_json_get_string(r, "updated_at"));
        csilk_json_add_string(item, "category_name", csilk_json_get_string(r, "category_name"));
        csilk_json_add_string(item, "asset_name", csilk_json_get_string(r, "asset_name"));
        csilk_json_add_string(
            item, "operator_username", csilk_json_get_string(r, "operator_username"));

        const csilk_json_t* direct_tags = csilk_json_get(r, "tags");
        if (direct_tags && csilk_json_is_array(direct_tags)) {
            csilk_json_add_array(item, "tags", csilk_json_copy(direct_tags));
        } else {
            const char*   tags_str = csilk_json_get_string(r, "tags");
            csilk_json_t* tags_arr = (tags_str && tags_str[0]) ? csilk_json_parse(tags_str) : NULL;
            if (!tags_arr || !csilk_json_is_array(tags_arr)) {
                if (tags_arr) {
                    csilk_json_free(tags_arr);
                }
                tags_arr = csilk_json_array();
            }
            csilk_json_add_array(item, "tags", tags_arr);
        }
        csilk_json_array_append(out_arr, item);
    }
    csilk_json_free(raw_rows);
    return out_arr;
}

csilk_json_t*
mf_daily_expense_repo_monthly_totals(csilk_db_pool_t* db_pool,
                                     int64_t          user_id,
                                     int64_t          ledger_id,
                                     const char*      pattern)
{
    if (ledger_id > 0) {
        return csilk_db_query_param_json_typed(
            db_pool,
            "SELECT de.expense_type, de.currency, SUM(de.amount) as amount "
            "FROM daily_expenses de LEFT JOIN assets a ON de.asset_id=a.id "
            "WHERE de.ledger_id=? AND (de.user_id=? OR EXISTS (SELECT 1 FROM ledgers _l WHERE "
            "_l.id=de.ledger_id AND _l.owner_id=?) OR EXISTS (SELECT 1 FROM ledger_members lm "
            "WHERE "
            "lm.ledger_id=de.ledger_id AND lm.user_id=?)) AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
                                                   "GROUP BY de.expense_type, de.currency",
            (const csilk_db_param_t[]){db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_text(pattern),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    } else {
        return csilk_db_query_param_json_typed(
            db_pool,
            "SELECT de.expense_type, de.currency, SUM(de.amount) as amount "
            "FROM daily_expenses de LEFT JOIN assets a ON de.asset_id=a.id "
            "WHERE de.user_id=? AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
                                                   "GROUP BY de.expense_type, de.currency",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_text(pattern),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    }
}

csilk_json_t*
mf_daily_expense_repo_monthly_by_category(csilk_db_pool_t* db_pool,
                                          int64_t          user_id,
                                          int64_t          ledger_id,
                                          const char*      pattern)
{
    if (ledger_id > 0) {
        return csilk_db_query_param_json_typed(
            db_pool,
            "SELECT c.name as category_name, de.expense_type, de.currency, SUM(de.amount) as "
            "amount "
            "FROM "
            "daily_expenses de JOIN categories c ON de.category_id=c.id "
            "LEFT JOIN assets a ON de.asset_id=a.id "
            "WHERE de.ledger_id=? AND (de.user_id=? OR EXISTS (SELECT 1 FROM ledgers _l WHERE "
            "_l.id=de.ledger_id AND _l.owner_id=?) OR EXISTS (SELECT 1 FROM ledger_members lm "
            "WHERE "
            "lm.ledger_id=de.ledger_id AND lm.user_id=?)) "
            "AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
                                                   "GROUP BY c.name, de.expense_type, de.currency",
            (const csilk_db_param_t[]){db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_text(pattern),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    } else {
        return csilk_db_query_param_json_typed(
            db_pool,
            "SELECT c.name as category_name, de.expense_type, de.currency, SUM(de.amount) as "
            "amount "
            "FROM "
            "daily_expenses de JOIN categories c ON de.category_id=c.id "
            "LEFT JOIN assets a ON de.asset_id=a.id "
            "WHERE de.user_id=? "
            "AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
                                                   "GROUP BY c.name, de.expense_type, de.currency",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_text(pattern),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    }
}

csilk_json_t*
mf_daily_expense_repo_monthly_by_tag(csilk_db_pool_t* db_pool,
                                     int64_t          user_id,
                                     int64_t          ledger_id,
                                     const char*      pattern)
{
    if (ledger_id > 0) {
        return csilk_db_query_param_json_typed(
            db_pool,
            "SELECT t.name as tag_name, de.currency, SUM(de.amount) as amount, COUNT(*) as count "
            "FROM "
            "daily_expenses "
            "de JOIN expense_tags et ON de.id=et.expense_id "
            "JOIN tags t ON et.tag_id=t.id "
            "LEFT JOIN assets a ON de.asset_id=a.id "
            "WHERE de.ledger_id=? AND (de.user_id=? OR EXISTS (SELECT 1 FROM ledgers _l WHERE "
            "_l.id=de.ledger_id AND _l.owner_id=?) OR EXISTS (SELECT 1 FROM ledger_members lm "
            "WHERE "
            "lm.ledger_id=de.ledger_id AND lm.user_id=?)) AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
                                                   "GROUP BY t.name, de.currency",
            (const csilk_db_param_t[]){db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_text(pattern),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    } else {
        return csilk_db_query_param_json_typed(
            db_pool,
            "SELECT t.name as tag_name, de.currency, SUM(de.amount) as amount, COUNT(*) as count "
            "FROM "
            "daily_expenses "
            "de JOIN expense_tags et ON de.id=et.expense_id "
            "JOIN tags t ON et.tag_id=t.id "
            "LEFT JOIN assets a ON de.asset_id=a.id "
            "WHERE de.user_id=? AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL("a") " "
                                                   "GROUP BY t.name, de.currency",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_text(pattern),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    }
}

csilk_json_t*
mf_daily_expense_repo_monthly_daily(csilk_db_pool_t* db_pool,
                                    int64_t          user_id,
                                    int64_t          ledger_id,
                                    const char*      pattern)
{
    if (ledger_id > 0) {
        return csilk_db_query_param_json_typed(
            db_pool,
            "SELECT substr(CAST(de.expense_date AS TEXT), 1, 10) as expense_date, "
            "de.expense_type, de.currency, SUM(de.amount) as amount "
            "FROM daily_expenses de LEFT JOIN assets a ON de.asset_id=a.id "
            "WHERE de.ledger_id=? AND (de.user_id=? OR EXISTS (SELECT 1 FROM ledgers _l WHERE "
            "_l.id=de.ledger_id AND _l.owner_id=?) OR EXISTS (SELECT 1 FROM ledger_members lm "
            "WHERE "
            "lm.ledger_id=de.ledger_id AND lm.user_id=?)) AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                "a") " "
                     "GROUP BY substr(CAST(de.expense_date AS TEXT), 1, 10), "
                     "de.expense_type, de.currency "
                     "ORDER BY substr(CAST(de.expense_date AS TEXT), 1, 10)",
            (const csilk_db_param_t[]){db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_text(pattern),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    } else {
        return csilk_db_query_param_json_typed(
            db_pool,
            "SELECT substr(CAST(de.expense_date AS TEXT), 1, 10) as expense_date, "
            "de.expense_type, de.currency, SUM(de.amount) as amount "
            "FROM daily_expenses de LEFT JOIN assets a ON de.asset_id=a.id "
            "WHERE de.user_id=? AND CAST(de.expense_date AS TEXT) LIKE ? "
            "AND " MF_RBAC_ASSET_UNMASKED_SQL(
                "a") " "
                     "GROUP BY substr(CAST(de.expense_date AS TEXT), 1, 10), "
                     "de.expense_type, de.currency "
                     "ORDER BY substr(CAST(de.expense_date AS TEXT), 1, 10)",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_text(pattern),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    }
}

int64_t
mf_daily_expense_repo_insert_str_key(csilk_db_pool_t* db_pool,
                                     int64_t          user_id,
                                     int64_t          ledger_id,
                                     int64_t          category_id,
                                     int64_t          asset_id,
                                     const char*      expense_type,
                                     const char*      amount_str,
                                     const char*      currency,
                                     const char*      date,
                                     const char*      note,
                                     const char*      idempotency_key)
{
    const char*   amt = (amount_str && amount_str[0]) ? amount_str : "0";
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "INSERT INTO daily_expenses "
        "(user_id,ledger_id,category_id,asset_id,expense_type,amount,currency,"
        "expense_date,note,idempotency_key) "
        "VALUES (?,?,?,?,?,?,?,?,?,NULLIF(?,'')) RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(user_id),
                                   db_param_i64(ledger_id),
                                   db_param_i64(category_id),
                                   db_param_i64(asset_id),
                                   db_param_text(expense_type),
                                   db_param_text(amt),
                                   db_param_text(currency ? currency : "CNY"),
                                   db_param_text(date),
                                   db_param_text(note ? note : ""),
                                   db_param_text(idempotency_key ? idempotency_key : ""),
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

int64_t
mf_daily_expense_repo_insert_str(csilk_db_pool_t* db_pool,
                                 int64_t          user_id,
                                 int64_t          ledger_id,
                                 int64_t          category_id,
                                 int64_t          asset_id,
                                 const char*      expense_type,
                                 const char*      amount_str,
                                 const char*      currency,
                                 const char*      date,
                                 const char*      note)
{
    return mf_daily_expense_repo_insert_str_key(db_pool,
                                                user_id,
                                                ledger_id,
                                                category_id,
                                                asset_id,
                                                expense_type,
                                                amount_str,
                                                currency,
                                                date,
                                                note,
                                                NULL);
}

int64_t
mf_daily_expense_repo_find_id_by_idempotency_key(csilk_db_pool_t* db_pool,
                                                 int64_t          user_id,
                                                 const char*      idempotency_key)
{
    if (!db_pool || user_id <= 0 || !idempotency_key || !idempotency_key[0]) {
        return 0;
    }
    csilk_json_t* rows = csilk_db_query_param_json_typed(
        db_pool,
        "SELECT id FROM daily_expenses WHERE user_id = ? AND idempotency_key = ? "
        "ORDER BY id LIMIT 1",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(idempotency_key), csilk_db_params_end()});
    if (!rows) {
        return 0;
    }
    int64_t id = 0;
    if (csilk_json_is_array(rows) && csilk_json_array_size(rows) > 0) {
        id = db_get_int(csilk_json_array_get(rows, 0), "id");
    }
    csilk_json_free(rows);
    return id;
}

int64_t
mf_daily_expense_repo_insert(csilk_db_pool_t* db_pool,
                             int64_t          user_id,
                             int64_t          ledger_id,
                             int64_t          category_id,
                             int64_t          asset_id,
                             const char*      expense_type,
                             double           amount,
                             const char*      currency,
                             const char*      date,
                             const char*      note)
{
    char amt[64];
    snprintf(amt, sizeof(amt), "%.6f", amount);
    return mf_daily_expense_repo_insert_str(db_pool,
                                            user_id,
                                            ledger_id,
                                            category_id,
                                            asset_id,
                                            expense_type,
                                            amt,
                                            currency,
                                            date,
                                            note);
}

int
mf_daily_expense_repo_get_snapshot(csilk_db_pool_t*             db_pool,
                                   int64_t                      user_id,
                                   int64_t                      ledger_id,
                                   int64_t                      id,
                                   mf_daily_expense_snapshot_t* out)
{
    csilk_json_t* row = csilk_db_query_param_json_typed(
        db_pool,
        "SELECT amount,expense_type,asset_id,currency,CAST(expense_date AS TEXT) AS "
        "expense_date,note FROM "
        "daily_expenses WHERE id=? AND (user_id=? OR (ledger_id=? AND EXISTS "
        "(SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=daily_expenses.ledger_id AND "
        "lm.user_id=?)))",
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(ledger_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    if (!row || csilk_json_array_size(row) == 0) {
        if (row) {
            csilk_json_free(row);
        }
        return -1;
    }
    const csilk_json_t* r = csilk_json_array_get(row, 0);
    out->amount = db_get_num(r, "amount");
    const char* et = csilk_json_get_string(r, "expense_type");
    strncpy(out->expense_type, et ? et : "", sizeof(out->expense_type) - 1);
    const char* cur = csilk_json_get_string(r, "currency");
    strncpy(out->currency, cur && cur[0] ? cur : "CNY", sizeof(out->currency) - 1);
    out->asset_id = (int64_t)db_get_int(r, "asset_id");
    const char* ed = csilk_json_get_string(r, "expense_date");
    if (ed) {
        snprintf(out->expense_date, sizeof(out->expense_date), "%s", ed);
    }
    const char* nt = csilk_json_get_string(r, "note");
    strncpy(out->note, nt ? nt : "", sizeof(out->note) - 1);
    csilk_json_free(row);
    return 0;
}

int
mf_daily_expense_repo_update_str(csilk_db_pool_t* db_pool,
                                 int64_t          user_id,
                                 int64_t          ledger_id,
                                 int64_t          id,
                                 int64_t          category_id,
                                 int64_t          asset_id,
                                 const char*      expense_type,
                                 const char*      amount_str,
                                 const char*      currency,
                                 const char*      date,
                                 const char*      note)
{
    const char*   amt = (amount_str && amount_str[0]) ? amount_str : "0";
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "UPDATE daily_expenses SET category_id=?,asset_id=?,expense_type=?,amount=?,currency=?,"
        "expense_date=?,note=?,updated_at=CURRENT_TIMESTAMP WHERE id=? AND (user_id=? OR "
        "(ledger_id=? AND EXISTS (SELECT 1 FROM ledger_members lm WHERE "
        "lm.ledger_id=daily_expenses.ledger_id AND lm.user_id=? AND lm.role IN "
        "('owner','editor')))) RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(category_id),
                                   db_param_i64(asset_id),
                                   db_param_text(expense_type ? expense_type : ""),
                                   db_param_text(amt),
                                   db_param_text(currency ? currency : "CNY"),
                                   db_param_text(date ? date : ""),
                                   db_param_text(note ? note : ""),
                                   db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(ledger_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    int ok = res ? csilk_json_array_size(res) > 0 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_daily_expense_repo_delete(csilk_db_pool_t* db_pool,
                             int64_t          user_id,
                             int64_t          ledger_id,
                             int64_t          id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "DELETE FROM daily_expenses WHERE id=? AND (user_id=? OR "
        "(ledger_id=? AND EXISTS (SELECT 1 FROM ledger_members lm WHERE "
        "lm.ledger_id=daily_expenses.ledger_id AND lm.user_id=? AND "
        "lm.role IN ('owner','editor')))) RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(ledger_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    int ok = res ? csilk_json_array_size(res) > 0 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : -1;
}

int
mf_daily_expense_repo_exists(csilk_db_pool_t* db_pool,
                             int64_t          user_id,
                             int64_t          ledger_id,
                             int64_t          id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "SELECT id FROM daily_expenses WHERE id=? AND (user_id=? OR "
        "(ledger_id=? AND EXISTS (SELECT 1 FROM ledger_members lm WHERE "
        "lm.ledger_id=daily_expenses.ledger_id AND lm.user_id=?)))",
        (const csilk_db_param_t[]){db_param_i64(id),
                                   db_param_i64(user_id),
                                   db_param_i64(ledger_id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});
    int ok = (res && csilk_json_array_size(res) > 0) ? 0 : 1;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int
mf_daily_expense_repo_tag_insert(csilk_db_pool_t* db_pool, int64_t expense_id, int64_t tag_id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        db_is_postgres() ? "INSERT INTO expense_tags (expense_id,tag_id) VALUES (?,?) "
                           "ON CONFLICT DO NOTHING"
                         : "INSERT OR IGNORE INTO expense_tags (expense_id,tag_id) VALUES (?,?)",
        (const csilk_db_param_t[]){
            db_param_i64(expense_id), db_param_i64(tag_id), csilk_db_params_end()});
    int ok = res ? 0 : -1;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int
mf_daily_expense_repo_tag_delete_all(csilk_db_pool_t* db_pool, int64_t expense_id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "DELETE FROM expense_tags WHERE expense_id=?",
        (const csilk_db_param_t[]){db_param_i64(expense_id), csilk_db_params_end()});
    int ok = res ? 0 : -1;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int64_t
mf_daily_expense_repo_get_or_create_tag(csilk_db_pool_t* db_pool,
                                        int64_t          user_id,
                                        int64_t          tag_id,
                                        const char*      tag_name,
                                        const char*      tag_color)
{
    if (tag_id > 0) {
        char tid_str[32];
        snprintf(tid_str, sizeof(tid_str), "%lld", (long long)tag_id);
        csilk_json_t* chk = csilk_db_query_param_json_typed(
            db_pool,
            "SELECT id FROM tags WHERE id=? AND user_id=?",
            (const csilk_db_param_t[]){
                db_param_text(tid_str), db_param_i64(user_id), csilk_db_params_end()});
        if (chk && csilk_json_array_size(chk) > 0) {
            int64_t id = db_get_int(csilk_json_array_get(chk, 0), "id");
            csilk_json_free(chk);
            return id;
        }
        if (chk) {
            csilk_json_free(chk);
        }
    }

    if (tag_name && tag_name[0]) {
        csilk_json_t* q_res = csilk_db_query_param_json_typed(
            db_pool,
            "SELECT id FROM tags WHERE user_id=? AND name=?",
            (const csilk_db_param_t[]){
                db_param_i64(user_id), db_param_text(tag_name), csilk_db_params_end()});
        if (q_res && csilk_json_array_size(q_res) > 0) {
            int64_t existing_id = db_get_int(csilk_json_array_get(q_res, 0), "id");
            csilk_json_free(q_res);
            return existing_id;
        }
        if (q_res) {
            csilk_json_free(q_res);
        }

        const char*   color = tag_color && tag_color[0] ? tag_color : "#3b82f6";
        csilk_json_t* ins_res = csilk_db_query_param_json_typed(
            db_pool,
            "INSERT INTO tags (user_id, name, color) VALUES (?, ?, ?) RETURNING id",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_text(tag_name),
                                       db_param_text(color),
                                       csilk_db_params_end()});
        if (ins_res && csilk_json_array_size(ins_res) > 0) {
            int64_t new_id = db_get_int(csilk_json_array_get(ins_res, 0), "id");
            csilk_json_free(ins_res);
            return new_id;
        }
        if (ins_res) {
            csilk_json_free(ins_res);
        }
    }
    return 0;
}
