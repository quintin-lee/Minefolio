#include "infrastructure/repositories/category_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int
mf_category_repo_list(csilk_db_pool_t* db_pool,
                      int64_t          user_id,
                      int64_t          ledger_id,
                      const char*      type,
                      mf_category_t**  out_list,
                      size_t*          out_count)
{
    csilk_db_pool_t* pool = db_pool;
    csilk_json_t*    rows = NULL;
    if (ledger_id > 0) {
        if (type && type[0]) {
            rows = csilk_db_query_param_json_typed(
                pool,
                "SELECT c.id, c.name, c.parent_id, c.type, c.asset_type, c.currency, "
                "c.icon, c.sort_order, c.created_at, COALESCE(c.updated_at, c.created_at) AS "
                "updated_at FROM categories c "
                "WHERE c.ledger_id=? AND (EXISTS (SELECT 1 FROM ledger_members lm WHERE "
                "lm.ledger_id=c.ledger_id AND lm.user_id=?)) "
                "AND c.type=? ORDER BY c.sort_order, c.name",
                (const csilk_db_param_t[]){db_param_i64(ledger_id), db_param_i64(user_id), db_param_text(type), csilk_db_params_end()});
        } else {
            rows = csilk_db_query_param_json_typed(
                pool,
                "SELECT c.id, c.name, c.parent_id, c.type, c.asset_type, c.currency, "
                "c.icon, c.sort_order, c.created_at, COALESCE(c.updated_at, c.created_at) AS "
                "updated_at FROM categories c "
                "WHERE c.ledger_id=? AND (EXISTS (SELECT 1 FROM ledger_members lm WHERE "
                "lm.ledger_id=c.ledger_id AND lm.user_id=?)) "
                "ORDER BY c.sort_order, c.name",
                (const csilk_db_param_t[]){db_param_i64(ledger_id), db_param_i64(user_id), csilk_db_params_end()});
        }
    } else {
        if (type && type[0]) {
            rows = csilk_db_query_param_json_typed(
                pool,
                "SELECT c.id, c.name, c.parent_id, c.type, c.asset_type, c.currency, "
                "c.icon, c.sort_order, c.created_at, COALESCE(c.updated_at, c.created_at) AS "
                "updated_at FROM categories c "
                "WHERE c.user_id=? AND c.ledger_id=? AND c.type=? ORDER BY c.sort_order, c.name",
                (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(ledger_id), db_param_text(type), csilk_db_params_end()});
        } else {
            rows = csilk_db_query_param_json_typed(
                pool,
                "SELECT c.id, c.name, c.parent_id, c.type, c.asset_type, c.currency, "
                "c.icon, c.sort_order, c.created_at, COALESCE(c.updated_at, c.created_at) AS "
                "updated_at FROM categories c "
                "WHERE c.user_id=? AND c.ledger_id=? ORDER BY c.sort_order, c.name",
                (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
        }
    }
    if (!rows) {
        *out_list = NULL;
        *out_count = 0;
        return 0;
    }

    size_t         n = csilk_json_array_size(rows);
    mf_category_t* list = n > 0 ? malloc(sizeof(mf_category_t) * n) : NULL;
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        list[i].id = db_get_int(r, "id");
        list[i].user_id = user_id;
        list[i].ledger_id = ledger_id;
        snprintf(list[i].name,
                 sizeof(list[i].name),
                 "%s",
                 csilk_json_get_string(r, "name") ? csilk_json_get_string(r, "name") : "");
        list[i].parent_id = db_get_int(r, "parent_id");
        snprintf(list[i].type,
                 sizeof(list[i].type),
                 "%s",
                 csilk_json_get_string(r, "type") ? csilk_json_get_string(r, "type") : "");
        snprintf(list[i].asset_type,
                 sizeof(list[i].asset_type),
                 "%s",
                 csilk_json_get_string(r, "asset_type") ? csilk_json_get_string(r, "asset_type")
                                                        : "");
        snprintf(list[i].currency,
                 sizeof(list[i].currency),
                 "%s",
                 csilk_json_get_string(r, "currency") ? csilk_json_get_string(r, "currency") : "");
        snprintf(list[i].icon,
                 sizeof(list[i].icon),
                 "%s",
                 csilk_json_get_string(r, "icon") ? csilk_json_get_string(r, "icon") : "");
        list[i].sort_order = (int)db_get_num(r, "sort_order");
        snprintf(list[i].created_at,
                 sizeof(list[i].created_at),
                 "%s",
                 csilk_json_get_string(r, "created_at") ? csilk_json_get_string(r, "created_at")
                                                        : "");
        snprintf(list[i].updated_at,
                 sizeof(list[i].updated_at),
                 "%s",
                 csilk_json_get_string(r, "updated_at") ? csilk_json_get_string(r, "updated_at")
                                                        : "");
    }
    csilk_json_free(rows);
    *out_list = list;
    *out_count = n;
    return 0;
}

int
mf_category_repo_children(csilk_db_pool_t* db_pool,
                          int64_t          user_id,
                          int64_t          ledger_id,
                          int64_t          parent_id,
                          mf_category_t**  out_list,
                          size_t*          out_count)
{
    csilk_db_pool_t* pool = db_pool;
    csilk_json_t*    rows = NULL;
    if (ledger_id > 0) {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT c.id, c.name, c.parent_id, c.type, c.asset_type, c.currency, c.icon, "
            "c.sort_order, "
            "c.created_at, COALESCE(c.updated_at, c.created_at) AS updated_at "
            "FROM categories c WHERE c.parent_id=? AND c.ledger_id=? AND (EXISTS (SELECT 1 FROM "
            "ledger_members lm WHERE lm.ledger_id=c.ledger_id AND lm.user_id=?)) "
            "ORDER BY c.sort_order, c.name",
            (const csilk_db_param_t[]){db_param_i64(parent_id), db_param_i64(ledger_id), db_param_i64(user_id), csilk_db_params_end()});
    } else {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT c.id, c.name, c.parent_id, c.type, c.asset_type, c.currency, c.icon, "
            "c.sort_order, "
            "c.created_at, COALESCE(c.updated_at, c.created_at) AS updated_at "
            "FROM categories c WHERE c.parent_id=? AND c.user_id=? AND c.ledger_id=? "
            "ORDER BY c.sort_order, c.name",
            (const csilk_db_param_t[]){db_param_i64(parent_id), db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
    }
    if (!rows) {
        *out_list = NULL;
        *out_count = 0;
        return 0;
    }
    size_t         n = csilk_json_array_size(rows);
    mf_category_t* list = n > 0 ? malloc(sizeof(mf_category_t) * n) : NULL;
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        list[i].id = db_get_int(r, "id");
        list[i].user_id = user_id;
        list[i].ledger_id = ledger_id;
        snprintf(list[i].name,
                 sizeof(list[i].name),
                 "%s",
                 csilk_json_get_string(r, "name") ? csilk_json_get_string(r, "name") : "");
        list[i].parent_id = db_get_int(r, "parent_id");
        snprintf(list[i].type,
                 sizeof(list[i].type),
                 "%s",
                 csilk_json_get_string(r, "type") ? csilk_json_get_string(r, "type") : "");
        snprintf(list[i].asset_type,
                 sizeof(list[i].asset_type),
                 "%s",
                 csilk_json_get_string(r, "asset_type") ? csilk_json_get_string(r, "asset_type")
                                                        : "");
        snprintf(list[i].currency,
                 sizeof(list[i].currency),
                 "%s",
                 csilk_json_get_string(r, "currency") ? csilk_json_get_string(r, "currency") : "");
        snprintf(list[i].icon,
                 sizeof(list[i].icon),
                 "%s",
                 csilk_json_get_string(r, "icon") ? csilk_json_get_string(r, "icon") : "");
        list[i].sort_order = (int)db_get_num(r, "sort_order");
        snprintf(list[i].created_at,
                 sizeof(list[i].created_at),
                 "%s",
                 csilk_json_get_string(r, "created_at") ? csilk_json_get_string(r, "created_at")
                                                        : "");
        snprintf(list[i].updated_at,
                 sizeof(list[i].updated_at),
                 "%s",
                 csilk_json_get_string(r, "updated_at") ? csilk_json_get_string(r, "updated_at")
                                                        : "");
    }
    csilk_json_free(rows);
    *out_list = list;
    *out_count = n;
    return 0;
}

int
mf_category_repo_count_children(csilk_db_pool_t* db_pool,
                                int64_t          user_id,
                                int64_t          ledger_id,
                                int64_t          parent_id,
                                int64_t*         out_count)
{
    csilk_json_t* rows = NULL;
    if (ledger_id > 0) {
        rows = csilk_db_query_param_json_typed(
            db_pool,
            "SELECT COUNT(*) AS cnt FROM categories WHERE parent_id=? AND ledger_id=? "
            "AND (EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=categories.ledger_id "
            "AND lm.user_id=?))",
            (const csilk_db_param_t[]){db_param_i64(parent_id), db_param_i64(ledger_id), db_param_i64(user_id), csilk_db_params_end()});
    } else {
        rows = csilk_db_query_param_json_typed(
            db_pool,
            "SELECT COUNT(*) AS cnt FROM categories WHERE parent_id=? "
            "AND user_id=? AND ledger_id=?",
            (const csilk_db_param_t[]){db_param_i64(parent_id), db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
    }
    *out_count = (rows && csilk_json_array_size(rows) > 0)
                     ? (int64_t)db_get_num(csilk_json_array_get(rows, 0), "cnt")
                     : 0;
    if (rows) {
        csilk_json_free(rows);
    }
    return 0;
}

int
mf_category_repo_create_key(csilk_db_pool_t*     db_pool,
                            int64_t              user_id,
                            int64_t              ledger_id,
                            const mf_category_t* cat,
                            const char*          idempotency_key,
                            int64_t*             out_id)
{
    char uid[32], lid[32], pid[32], sort[16];
    snprintf(uid, sizeof(uid), "%lld", (long long)user_id);
    snprintf(lid, sizeof(lid), "%lld", (long long)ledger_id);
    snprintf(pid, sizeof(pid), "%lld", (long long)cat->parent_id);
    snprintf(sort, sizeof(sort), "%d", cat->sort_order);
    const char* idem = idempotency_key ? idempotency_key : "";
    const char* params_parent[] = {uid,
                                   lid,
                                   cat->name,
                                   pid,
                                   cat->type,
                                   cat->asset_type,
                                   cat->currency,
                                   cat->icon,
                                   sort,
                                   idem,
                                   NULL};
    const char* params_root[] = {uid,
                                 lid,
                                 cat->name,
                                 cat->type,
                                 cat->asset_type,
                                 cat->currency,
                                 cat->icon,
                                 sort,
                                 idem,
                                 NULL};
    const char* sql =
        cat->parent_id > 0
            ? "INSERT INTO categories (user_id, ledger_id, name, parent_id, type, asset_type, "
              "currency, icon, sort_order, idempotency_key) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, "
              "NULLIF(?,'')) RETURNING id"
            : "INSERT INTO categories (user_id, ledger_id, name, type, asset_type, currency, icon, "
              "sort_order, idempotency_key) VALUES (?, ?, ?, ?, ?, ?, ?, ?, NULLIF(?,'')) "
              "RETURNING id";
    csilk_json_t* res =
        csilk_db_query_param_json(db_pool, sql, cat->parent_id > 0 ? params_parent : params_root);
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }
    *out_id = db_get_int(csilk_json_array_get(res, 0), "id");
    csilk_json_free(res);
    return 0;
}

int
mf_category_repo_create(csilk_db_pool_t*     db_pool,
                        int64_t              user_id,
                        int64_t              ledger_id,
                        const mf_category_t* cat,
                        int64_t*             out_id)
{
    return mf_category_repo_create_key(db_pool, user_id, ledger_id, cat, NULL, out_id);
}

int
mf_category_repo_update(csilk_db_pool_t*     db_pool,
                        int64_t              user_id,
                        int64_t              ledger_id,
                        int64_t              id,
                        const mf_category_t* cat)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "UPDATE categories SET name=?, type=?, asset_type=?, currency=?, icon=?, sort_order=?, "
        "updated_at=CURRENT_TIMESTAMP "
        "WHERE id=? AND ( "
        "  (user_id=? AND ledger_id=?) OR "
        "  (ledger_id=? AND ledger_id > 0 AND EXISTS ( "
        "    SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=categories.ledger_id AND "
        "lm.user_id=? AND lm.role IN ('owner','editor') "
        "  )) "
        ") RETURNING id",
        (const csilk_db_param_t[]){db_param_text(cat->name), db_param_text(cat->type), db_param_text(cat->asset_type), db_param_text(cat->currency), db_param_text(cat->icon), db_param_i64(cat->sort_order), db_param_i64(id), db_param_i64(user_id), db_param_i64(ledger_id), db_param_i64(ledger_id), db_param_i64(user_id), csilk_db_params_end()});
    int ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : 1;
}

int
mf_category_repo_delete(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "DELETE FROM categories WHERE id=? AND ( "
        "  (user_id=? AND ledger_id=?) OR "
        "  (ledger_id=? AND ledger_id > 0 AND EXISTS ( "
        "    SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=categories.ledger_id AND "
        "lm.user_id=? AND lm.role IN ('owner','editor') "
        "  )) "
        ") RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(id), db_param_i64(user_id), db_param_i64(ledger_id), db_param_i64(ledger_id), db_param_i64(user_id), csilk_db_params_end()});
    int ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok ? 0 : 1;
}

int64_t
mf_category_repo_find_or_create(csilk_db_pool_t* db_pool,
                                int64_t          user_id,
                                int64_t          ledger_id,
                                const char*      name,
                                int64_t          parent_id,
                                const char*      type,
                                const char*      asset_type,
                                const char*      icon,
                                int              sort_order)
{
    const char* safe_type = (type && type[0]) ? type : "asset";
    const char* at = asset_type && asset_type[0] ? asset_type : "cash";
    const char* ic = icon && icon[0] ? icon : "";
    const char* ins_sql = NULL;
    if (parent_id > 0) {
        ins_sql = db_is_postgres()
                      ? "INSERT INTO categories (user_id, ledger_id, name, parent_id, type, "
                        "asset_type, currency, icon, sort_order) VALUES (?, ?, ?, ?, ?, ?, 'CNY', "
                        "?, ?) ON CONFLICT DO NOTHING RETURNING id"
                      : "INSERT OR IGNORE INTO categories (user_id, ledger_id, name, parent_id, "
                        "type, asset_type, currency, icon, sort_order) VALUES (?, ?, ?, ?, ?, ?, "
                        "'CNY', ?, ?) RETURNING id";
    } else {
        ins_sql = db_is_postgres()
                      ? "INSERT INTO categories (user_id, ledger_id, name, type, asset_type, "
                        "currency, icon, sort_order) VALUES (?, ?, ?, ?, ?, 'CNY', ?, ?) "
                        "ON CONFLICT DO NOTHING RETURNING id"
                      : "INSERT OR IGNORE INTO categories (user_id, ledger_id, name, type, "
                        "asset_type, currency, icon, sort_order) VALUES (?, ?, ?, ?, ?, 'CNY', ?, "
                        "?) RETURNING id";
    }
    csilk_json_t* res =
        parent_id > 0
            ? csilk_db_query_param_json_typed(db_pool,
                                              ins_sql,
                                              (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(ledger_id), db_param_text(name), db_param_i64(parent_id), db_param_text(safe_type), db_param_text(at), db_param_text(ic), db_param_i64(sort_order), csilk_db_params_end()})
            : csilk_db_query_param_json_typed(db_pool,
                                              ins_sql,
                                              (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(ledger_id), db_param_text(name), db_param_text(safe_type), db_param_text(at), db_param_text(ic), db_param_i64(sort_order), csilk_db_params_end()});
    int64_t id = (res && csilk_json_array_size(res) > 0)
                     ? db_get_int(csilk_json_array_get(res, 0), "id")
                     : 0;
    if (res) {
        csilk_json_free(res);
    }
    if (id > 0) {
        return id;
    }

    /* 命中唯一索引（既有记录或并发插入）时回查 ID */
    csilk_json_t* chk = NULL;
    if (ledger_id > 0) {
        chk = parent_id > 0 ? csilk_db_query_param_json_typed(
                                  db_pool,
                                  "SELECT id FROM categories WHERE ledger_id=? AND "
                                  "type=? AND name=? AND parent_id=?",
                                  (const csilk_db_param_t[]){db_param_i64(ledger_id), db_param_text(safe_type), db_param_text(name), db_param_i64(parent_id), csilk_db_params_end()})
                            : csilk_db_query_param_json_typed(
                                  db_pool,
                                  "SELECT id FROM categories WHERE ledger_id=? AND "
                                  "type=? AND name=? AND parent_id IS NULL",
                                  (const csilk_db_param_t[]){db_param_i64(ledger_id), db_param_text(safe_type), db_param_text(name), csilk_db_params_end()});
    } else {
        chk = parent_id > 0 ? csilk_db_query_param_json_typed(
                                  db_pool,
                                  "SELECT id FROM categories WHERE user_id=? AND "
                                  "ledger_id=? AND type=? AND name=? AND parent_id=?",
                                  (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(ledger_id), db_param_text(safe_type), db_param_text(name), db_param_i64(parent_id), csilk_db_params_end()})
                            : csilk_db_query_param_json_typed(
                                  db_pool,
                                  "SELECT id FROM categories WHERE user_id=? AND "
                                  "ledger_id=? AND type=? AND name=? AND parent_id IS NULL",
                                  (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(ledger_id), db_param_text(safe_type), db_param_text(name), csilk_db_params_end()});
    }
    if (chk && csilk_json_array_size(chk) > 0) {
        id = db_get_int(csilk_json_array_get(chk, 0), "id");
    }
    if (chk) {
        csilk_json_free(chk);
    }
    return id;
}

int
mf_category_repo_insert_children_batch(csilk_db_pool_t*                db_pool,
                                       int64_t                         user_id,
                                       int64_t                         ledger_id,
                                       int64_t                         parent_id,
                                       const char*                     type,
                                       const mf_category_child_seed_t* items,
                                       size_t                          count)
{
    if (!db_pool || parent_id <= 0 || !items || count == 0) {
        return 0;
    }
    const char* safe_type = (type && type[0]) ? type : "asset";
    int         is_pg = db_is_postgres();

    /* 每批最多 7 行（7 * 8 = 56 个参数，低于 csilk PG_MAX_PARAMS=64 上限） */
    const size_t max_batch = 7;
    for (size_t offset = 0; offset < count; offset += max_batch) {
        size_t batch = count - offset;
        if (batch > max_batch) {
            batch = max_batch;
        }

        char             sql[1024];
        mf_sql_builder_t qb;
        mf_sql_init(&qb, sql, sizeof(sql));
        mf_sql_append(
            &qb,
            is_pg ? "INSERT INTO categories (user_id, ledger_id, name, parent_id, type, "
                    "asset_type, currency, icon, sort_order) VALUES "
                  : "INSERT OR IGNORE INTO categories (user_id, ledger_id, name, parent_id, "
                    "type, asset_type, currency, icon, sort_order) VALUES ");

        for (size_t i = 0; i < batch; i++) {
            const mf_category_child_seed_t* it = &items[offset + i];
            const char* at = (it->asset_type && it->asset_type[0]) ? it->asset_type : "cash";
            const char* ic = (it->icon && it->icon[0]) ? it->icon : "";

            mf_sql_append(&qb,
                          i > 0 ? ", (?, ?, ?, ?, ?, ?, 'CNY', ?, ?)"
                                : "(?, ?, ?, ?, ?, ?, 'CNY', ?, ?)");
            mf_sql_bind_i64(&qb, user_id);
            mf_sql_bind_i64(&qb, ledger_id);
            mf_sql_bind_str(&qb, it->name ? it->name : "");
            mf_sql_bind_i64(&qb, parent_id);
            mf_sql_bind_str(&qb, safe_type);
            mf_sql_bind_str(&qb, at);
            mf_sql_bind_str(&qb, ic);
            mf_sql_bind_int(&qb, it->sort_order);
        }

        if (is_pg) {
            mf_sql_append(&qb, " ON CONFLICT DO NOTHING");
        }
        if (!mf_sql_ok(&qb)) {
            return -1;
        }

        if (csilk_db_exec_param(db_pool, mf_sql_str(&qb), mf_sql_params(&qb)) != 0) {
            return -1;
        }
    }
    return 0;
}

int
mf_category_repo_exists_sibling(csilk_db_pool_t* db_pool,
                                int64_t          user_id,
                                int64_t          ledger_id,
                                int64_t          parent_id,
                                const char*      type,
                                const char*      name,
                                int64_t          exclude_id)
{
    if (!db_pool || !name || !name[0]) {
        return 0;
    }
    const char* safe_type = (type && type[0]) ? type : "asset";

    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));

    if (ledger_id > 0) {
        mf_sql_append(&qb, "SELECT id FROM categories WHERE ledger_id=? AND type=? AND name=?");
        mf_sql_bind_i64(&qb, ledger_id);
    } else {
        mf_sql_append(&qb,
                      "SELECT id FROM categories WHERE user_id=? AND (ledger_id IS NULL OR "
                      "ledger_id<=0) AND type=? AND name=?");
        mf_sql_bind_i64(&qb, user_id);
    }
    mf_sql_bind_str(&qb, safe_type);
    mf_sql_bind_str(&qb, name);

    if (parent_id > 0) {
        mf_sql_append(&qb, " AND parent_id=?");
        mf_sql_bind_i64(&qb, parent_id);
    } else {
        mf_sql_append(&qb, " AND parent_id IS NULL");
    }

    if (exclude_id > 0) {
        mf_sql_append(&qb, " AND id<>?");
        mf_sql_bind_i64(&qb, exclude_id);
    }
    mf_sql_append(&qb, " LIMIT 1");
    if (!mf_sql_ok(&qb)) {
        return 0;
    }

    csilk_json_t* res = csilk_db_query_param_json(db_pool, mf_sql_str(&qb), mf_sql_params(&qb));
    int           found = (res && csilk_json_array_size(res) > 0) ? 1 : 0;
    if (res) {
        csilk_json_free(res);
    }
    return found;
}

int
mf_category_repo_get_parent_id(csilk_db_pool_t* db_pool,
                               int64_t          user_id,
                               int64_t          ledger_id,
                               int64_t          id,
                               int64_t*         out_parent_id)
{
    if (!db_pool || id <= 0 || !out_parent_id) {
        return -1;
    }
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "SELECT parent_id FROM categories WHERE id=? AND ( "
        "  (user_id=? AND ledger_id=?) OR "
        "  (ledger_id=? AND ledger_id > 0 AND EXISTS ( "
        "    SELECT 1 FROM ledger_members lm WHERE lm.ledger_id=categories.ledger_id AND "
        "lm.user_id=? "
        "  )) "
        ") LIMIT 1",
        (const csilk_db_param_t[]){db_param_i64(id), db_param_i64(user_id), db_param_i64(ledger_id), db_param_i64(ledger_id), db_param_i64(user_id), csilk_db_params_end()});
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return 1;
    }
    *out_parent_id = db_get_int(csilk_json_array_get(res, 0), "parent_id");
    csilk_json_free(res);
    return 0;
}

int
mf_category_repo_exists(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id, int64_t id)
{
    csilk_json_t* res = NULL;
    if (ledger_id > 0) {
        res = csilk_db_query_param_json_typed(
            db_pool,
            "SELECT id FROM categories WHERE id=? AND ledger_id=? AND (user_id=? OR EXISTS (SELECT "
            "1 FROM ledger_members lm WHERE lm.ledger_id=categories.ledger_id AND lm.user_id=?))",
            (const csilk_db_param_t[]){db_param_i64(id), db_param_i64(ledger_id), db_param_i64(user_id), db_param_i64(user_id), csilk_db_params_end()});
    } else {
        res = csilk_db_query_param_json_typed(
            db_pool,
            "SELECT id FROM categories WHERE id=? AND user_id=? AND (ledger_id=? OR ledger_id IS NULL)",
            (const csilk_db_param_t[]){db_param_i64(id), db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
    }
    int ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int
mf_category_repo_exists_for_user(csilk_db_pool_t* db_pool, int64_t user_id, int64_t id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        "SELECT id FROM categories WHERE id=? AND ((user_id=? AND (ledger_id IS NULL OR ledger_id=0 "
        "OR NOT EXISTS (SELECT 1 FROM ledgers _l0 WHERE _l0.id=categories.ledger_id))) "
        "OR EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id=categories.ledger_id AND _l.owner_id=?) "
        "OR EXISTS (SELECT 1 FROM ledger_members _lm WHERE _lm.ledger_id=categories.ledger_id "
        "AND _lm.user_id=?))",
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

int
mf_category_repo_is_seeded(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id)
{
    csilk_json_t* res = NULL;
    if (ledger_id > 0) {
        res = csilk_db_query_param_json_typed(
            db_pool,
            "SELECT 1 FROM category_seed_state WHERE ledger_id=? "
            "UNION SELECT 1 FROM categories WHERE ledger_id=? LIMIT 1",
            (const csilk_db_param_t[]){db_param_i64(ledger_id), db_param_i64(ledger_id), csilk_db_params_end()});
    } else {
        res = csilk_db_query_param_json_typed(
            db_pool,
            "SELECT 1 FROM category_seed_state WHERE user_id=? AND ledger_id=?",
            (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
    }
    int ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

void
mf_category_repo_mark_seeded(csilk_db_pool_t* db_pool, int64_t user_id, int64_t ledger_id)
{
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        db_is_postgres()
            ? "INSERT INTO category_seed_state (user_id, ledger_id) VALUES (?, ?) "
              "ON CONFLICT (user_id, ledger_id) DO NOTHING"
            : "INSERT OR IGNORE INTO category_seed_state (user_id, ledger_id) VALUES (?, ?)",
        (const csilk_db_param_t[]){db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
    if (res) {
        csilk_json_free(res);
    }
}

void
mf_category_repo_free_list(mf_category_t* list, size_t count)
{
    (void)count;
    free(list);
}

int
mf_category_repo_find_by_name(csilk_db_pool_t* db_pool,
                              int64_t          user_id,
                              int64_t          ledger_id,
                              const char*      name,
                              int64_t*         out_id,
                              char*            out_name,
                              size_t           out_name_size)
{
    if (!db_pool || user_id <= 0 || !name || !name[0]) {
        return -1;
    }
    csilk_db_pool_t* pool = db_pool;
    char             lid[32];
    csilk_json_t*    res = NULL;
    if (ledger_id > 0) {
        snprintf(lid, sizeof(lid), "%lld", (long long)ledger_id);
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, name FROM categories WHERE user_id=? AND ledger_id=? AND name=?",
            (const csilk_db_param_t[]){db_param_i64(user_id), db_param_text(lid), db_param_text(name), csilk_db_params_end()});
    }
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, name FROM categories WHERE user_id=? AND name=?",
            (const csilk_db_param_t[]){db_param_i64(user_id), db_param_text(name), csilk_db_params_end()});
    }
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }
    const csilk_json_t* row = csilk_json_array_get(res, 0);
    if (out_id) {
        *out_id = db_get_int(row, "id");
    }
    if (out_name && out_name_size > 0) {
        const char* nm = csilk_json_get_string(row, "name");
        strncpy(out_name, nm ? nm : "", out_name_size - 1);
        out_name[out_name_size - 1] = '\0';
    }
    csilk_json_free(res);
    return 0;
}

int
mf_category_repo_find_first_by_type(csilk_db_pool_t* db_pool,
                                    int64_t          user_id,
                                    int64_t          ledger_id,
                                    const char*      type,
                                    int64_t*         out_id,
                                    char*            out_name,
                                    size_t           out_name_size)
{
    if (!db_pool || user_id <= 0 || !type || !type[0]) {
        return -1;
    }
    csilk_db_pool_t* pool = db_pool;
    char             lid[32];
    csilk_json_t*    res = NULL;
    if (ledger_id > 0) {
        snprintf(lid, sizeof(lid), "%lld", (long long)ledger_id);
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, name FROM categories WHERE user_id=? AND ledger_id=? AND type=? LIMIT 1",
            (const csilk_db_param_t[]){db_param_i64(user_id), db_param_text(lid), db_param_text(type), csilk_db_params_end()});
    }
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        res = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, name FROM categories WHERE user_id=? AND type=? LIMIT 1",
            (const csilk_db_param_t[]){db_param_i64(user_id), db_param_text(type), csilk_db_params_end()});
    }
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }
    const csilk_json_t* row = csilk_json_array_get(res, 0);
    if (out_id) {
        *out_id = db_get_int(row, "id");
    }
    if (out_name && out_name_size > 0) {
        const char* nm = csilk_json_get_string(row, "name");
        strncpy(out_name, nm ? nm : "", out_name_size - 1);
        out_name[out_name_size - 1] = '\0';
    }
    csilk_json_free(res);
    return 0;
}
