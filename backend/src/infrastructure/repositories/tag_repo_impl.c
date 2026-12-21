#include "infrastructure/repositories/tag_repo_impl.h"
#include "infrastructure/repositories/sync_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int
mf_tag_repo_list_paged_since(csilk_db_pool_t* db_pool,
                             int64_t          user_id,
                             int64_t          page,
                             int64_t          page_size,
                             const char*      updated_since,
                             mf_tag_t**       out_list,
                             size_t*          out_count,
                             int64_t*         out_total)
{
    csilk_db_pool_t* pool = db_pool;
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

    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, " WHERE user_id=?");
    mf_sql_clause_bind_i64(&where, user_id);
    mf_sync_append_updated_since_clause(&where, "COALESCE(updated_at, created_at)", updated_since);
    if (!mf_sql_clause_ok(&where)) {
        return -1;
    }

    if (out_total) {
        char             cnt_buf[512];
        mf_sql_builder_t cnt_qb;
        mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));
        mf_sql_append(&cnt_qb, "SELECT COUNT(*) AS cnt FROM tags");
        mf_sql_append_clause(&cnt_qb, &where);
        csilk_json_t* c_rows =
            mf_sql_ok(&cnt_qb)
                ? csilk_db_query_param_json(pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb))
                : NULL;
        *out_total = (c_rows && csilk_json_array_size(c_rows) > 0)
                         ? db_get_int(csilk_json_array_get(c_rows, 0), "cnt")
                         : 0;
        if (c_rows) {
            csilk_json_free(c_rows);
        }
    }

    char             list_buf[640];
    mf_sql_builder_t list_qb;
    mf_sql_init(&list_qb, list_buf, sizeof(list_buf));
    mf_sql_append(&list_qb,
                  "SELECT id, user_id, name, color, created_at, COALESCE(updated_at, created_at) "
                  "AS updated_at FROM tags");
    mf_sql_append_clause(&list_qb, &where);
    mf_sql_append(&list_qb, " ORDER BY name LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&list_qb, page_size);
    mf_sql_bind_i64(&list_qb, offset);

    csilk_json_t* rows =
        mf_sql_ok(&list_qb)
            ? csilk_db_query_param_json(pool, mf_sql_str(&list_qb), mf_sql_params(&list_qb))
            : NULL;

    if (!rows) {
        *out_list = NULL;
        *out_count = 0;
        return 0;
    }

    size_t    n = csilk_json_array_size(rows);
    mf_tag_t* list = n > 0 ? (mf_tag_t*)calloc(n, sizeof(mf_tag_t)) : NULL;
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        list[i].id = db_get_int(r, "id");
        list[i].user_id = db_get_int(r, "user_id");
        snprintf(list[i].name,
                 sizeof(list[i].name),
                 "%s",
                 csilk_json_get_string(r, "name") ? csilk_json_get_string(r, "name") : "");
        snprintf(list[i].color,
                 sizeof(list[i].color),
                 "%s",
                 csilk_json_get_string(r, "color") ? csilk_json_get_string(r, "color") : "");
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
mf_tag_repo_list_paged(csilk_db_pool_t* db_pool,
                       int64_t          user_id,
                       int64_t          page,
                       int64_t          page_size,
                       mf_tag_t**       out_list,
                       size_t*          out_count,
                       int64_t*         out_total)
{
    return mf_tag_repo_list_paged_since(
        db_pool, user_id, page, page_size, NULL, out_list, out_count, out_total);
}

int
mf_tag_repo_list(csilk_db_pool_t* db_pool, int64_t user_id, mf_tag_t** out_list, size_t* out_count)
{
    return mf_tag_repo_list_paged(db_pool, user_id, 1, 500, out_list, out_count, NULL);
}

int
mf_tag_repo_find_by_id(csilk_db_pool_t* db_pool, int64_t user_id, int64_t id, mf_tag_t* out)
{
    csilk_db_pool_t* pool = db_pool;
    csilk_json_t*    rows = csilk_db_query_param_json_typed(
        pool,
        "SELECT id, user_id, name, color, created_at, COALESCE(updated_at, created_at) AS "
           "updated_at FROM tags WHERE id=? AND user_id=?",
        (const csilk_db_param_t[]){db_param_i64(id), db_param_i64(user_id), csilk_db_params_end()});

    if (!rows || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return 1; /* not found */
    }

    csilk_json_t* r = csilk_json_array_get(rows, 0);
    out->id = db_get_int(r, "id");
    out->user_id = db_get_int(r, "user_id");
    snprintf(out->name,
             sizeof(out->name),
             "%s",
             csilk_json_get_string(r, "name") ? csilk_json_get_string(r, "name") : "");
    snprintf(out->color,
             sizeof(out->color),
             "%s",
             csilk_json_get_string(r, "color") ? csilk_json_get_string(r, "color") : "");
    snprintf(out->created_at,
             sizeof(out->created_at),
             "%s",
             csilk_json_get_string(r, "created_at") ? csilk_json_get_string(r, "created_at") : "");
    snprintf(out->updated_at,
             sizeof(out->updated_at),
             "%s",
             csilk_json_get_string(r, "updated_at") ? csilk_json_get_string(r, "updated_at") : "");
    csilk_json_free(rows);
    return 0;
}

int
mf_tag_repo_suggestions(csilk_db_pool_t* db_pool,
                        int64_t          user_id,
                        const char*      prefix,
                        mf_tag_t**       out_list,
                        size_t*          out_count)
{
    csilk_db_pool_t* pool = db_pool;
    char             sql[256];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "SELECT id, name, color FROM tags WHERE user_id=?");
    mf_sql_bind_i64(&qb, user_id);

    if (prefix && prefix[0] != '\0') {
        char pattern[256];
        snprintf(pattern, sizeof(pattern), "%%%s%%", prefix);
        mf_sql_append(&qb, " AND name LIKE ? LIMIT 10");
        mf_sql_bind_str_copy(&qb, pattern);
    } else {
        mf_sql_append(&qb, " LIMIT 20");
    }
    if (!mf_sql_ok(&qb)) {
        *out_list = NULL;
        *out_count = 0;
        return -1;
    }

    csilk_json_t* rows = csilk_db_query_param_json(pool, mf_sql_str(&qb), mf_sql_params(&qb));

    if (!rows) {
        *out_list = NULL;
        *out_count = 0;
        return 0;
    }

    size_t    n = csilk_json_array_size(rows);
    mf_tag_t* list = n > 0 ? (mf_tag_t*)malloc(sizeof(mf_tag_t) * n) : NULL;
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        list[i].id = db_get_int(r, "id");
        strncpy(list[i].name,
                csilk_json_get_string(r, "name") ? csilk_json_get_string(r, "name") : "",
                sizeof(list[i].name) - 1);
        strncpy(list[i].color,
                csilk_json_get_string(r, "color") ? csilk_json_get_string(r, "color") : "",
                sizeof(list[i].color) - 1);
    }
    csilk_json_free(rows);
    *out_list = list;
    *out_count = n;
    return 0;
}

int
mf_tag_repo_create_key(csilk_db_pool_t* db_pool,
                       int64_t          user_id,
                       const char*      name,
                       const char*      color,
                       const char*      idempotency_key,
                       int64_t*         out_id)
{
    csilk_db_pool_t* pool = db_pool;
    const char*      col = (color && color[0]) ? color : "#666666";
    const char*      idem = idempotency_key ? idempotency_key : "";
    csilk_json_t*    res = csilk_db_query_param_json_typed(
        pool,
        "INSERT INTO tags (user_id, name, color, idempotency_key) VALUES (?, ?, ?, NULLIF(?,'')) "
           "RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(user_id),
                                      db_param_text(name),
                                      db_param_text(col),
                                      db_param_text(idem),
                                      csilk_db_params_end()});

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
mf_tag_repo_create(
    csilk_db_pool_t* db_pool, int64_t user_id, const char* name, const char* color, int64_t* out_id)
{
    return mf_tag_repo_create_key(db_pool, user_id, name, color, NULL, out_id);
}

int
mf_tag_repo_update(
    csilk_db_pool_t* db_pool, int64_t user_id, int64_t id, const char* name, const char* color)
{
    csilk_db_pool_t* pool = db_pool;
    const char*      n = name ? name : "";
    const char*      c = (color && color[0]) ? color : "";

    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "UPDATE tags SET name=?, color=?, updated_at=CURRENT_TIMESTAMP WHERE id=? AND user_id=? "
        "RETURNING id",
        (const csilk_db_param_t[]){db_param_text(n),
                                   db_param_text(c),
                                   db_param_i64(id),
                                   db_param_i64(user_id),
                                   csilk_db_params_end()});

    int ok = (res && csilk_json_array_size(res) > 0) ? 0 : 1;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

int
mf_tag_repo_delete(csilk_db_pool_t* db_pool, int64_t user_id, int64_t id)
{
    csilk_db_pool_t* pool = db_pool;
    csilk_json_t*    res = csilk_db_query_param_json_typed(
        pool,
        "DELETE FROM tags WHERE id=? AND user_id=? RETURNING id",
        (const csilk_db_param_t[]){db_param_i64(id), db_param_i64(user_id), csilk_db_params_end()});

    int ok = (res && csilk_json_array_size(res) > 0) ? 0 : 1;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

void
mf_tag_repo_free_list(mf_tag_t* list, size_t count)
{
    (void)count;
    free(list);
}

int
mf_tag_repo_seed_version(csilk_db_pool_t* db_pool, int64_t user_id)
{
    csilk_db_pool_t* pool = db_pool;
    csilk_json_t*    res = csilk_db_query_param_json_typed(
        pool,
        "SELECT seed_version FROM tag_seed_state WHERE user_id=?",
        (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    if (!res) {
        return -1;
    }
    int version = csilk_json_array_size(res) > 0
                      ? db_get_int(csilk_json_array_get(res, 0), "seed_version")
                      : 0;
    csilk_json_free(res);
    return version;
}

void
mf_tag_repo_mark_seeded(csilk_db_pool_t* db_pool, int64_t user_id, int version)
{
    csilk_db_pool_t* pool = db_pool;
    csilk_json_t*    res = csilk_db_query_param_json_typed(
        pool,
        db_is_postgres() ? "INSERT INTO tag_seed_state (user_id) VALUES (?) "
                              "ON CONFLICT (user_id) DO NOTHING"
                            : "INSERT OR IGNORE INTO tag_seed_state (user_id) VALUES (?)",
        (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    if (res) {
        csilk_json_free(res);
    }

    res = csilk_db_query_param_json_typed(
        pool,
        "UPDATE tag_seed_state SET seed_version=? WHERE user_id=?",
        (const csilk_db_param_t[]){
            db_param_i64(version), db_param_i64(user_id), csilk_db_params_end()});
    if (res) {
        csilk_json_free(res);
    }
}

int64_t
mf_tag_repo_find_or_create(csilk_db_pool_t* db_pool,
                           int64_t          user_id,
                           const char*      name,
                           const char*      color)
{
    csilk_db_pool_t* pool = db_pool;
    if (!name || !name[0] || user_id <= 0) {
        return 0;
    }

    csilk_json_t* found = csilk_db_query_param_json_typed(
        pool,
        "SELECT id FROM tags WHERE user_id=? AND name=?",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(name), csilk_db_params_end()});
    if (!found) {
        return 0;
    }
    if (csilk_json_array_size(found) > 0) {
        int64_t id = db_get_int(csilk_json_array_get(found, 0), "id");
        csilk_json_free(found);
        return id;
    }
    csilk_json_free(found);

    /* 幂等插入：并发或重名时不会产生重复行 */
    const char*   col = (color && color[0]) ? color : "#666666";
    csilk_json_t* inserted = csilk_db_query_param_json_typed(
        pool,
        db_is_postgres()
            ? "INSERT INTO tags (user_id, name, color) VALUES (?, ?, ?) "
              "ON CONFLICT (user_id, name) DO NOTHING RETURNING id"
            : "INSERT OR IGNORE INTO tags (user_id, name, color) VALUES (?, ?, ?) RETURNING id",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(name), db_param_text(col), csilk_db_params_end()});
    int64_t id = (inserted && csilk_json_array_size(inserted) > 0)
                     ? db_get_int(csilk_json_array_get(inserted, 0), "id")
                     : 0;
    if (inserted) {
        csilk_json_free(inserted);
    }
    if (id > 0) {
        return id;
    }

    /* 冲突（或驱动未返回 id）时回查现有行 */
    csilk_json_t* again = csilk_db_query_param_json_typed(
        pool,
        "SELECT id FROM tags WHERE user_id=? AND name=?",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(name), csilk_db_params_end()});
    if (!again || csilk_json_array_size(again) == 0) {
        if (again) {
            csilk_json_free(again);
        }
        return 0;
    }
    id = db_get_int(csilk_json_array_get(again, 0), "id");
    csilk_json_free(again);
    return id;
}
