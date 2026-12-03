#include "infrastructure/repositories/notification_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static void
fmt_i64(int64_t v, char out[static 32])
{
    snprintf(out, 32, "%lld", (long long)v);
}

/*
 * 通知作用域过滤约定：
 *   - 始终按 user_id 隔离。
 *   - ledger_id > 0 时故意使用 `(ledger_id = ? OR ledger_id = 0)`：ledger_id = 0 代表跨账本
 *     全局消息（如系统公告、全局任务/调度通知），在用户切到具体账本作用域或对单个账本
 *     执行全部已读/清空已读时均应保持可见与可操作，切勿收窄为严格 `ledger_id = ?`。
 *   - ledger_id <= 0 时不限制账本（查询/操作该用户全部消息）。
 */
static void
append_scope_filters(mf_sql_builder_t* qb,
                     int64_t           user_id,
                     int64_t           ledger_id,
                     const char*       category,
                     const char*       col_prefix)
{
    const char* pfx = col_prefix ? col_prefix : "";
    mf_sql_appendf(qb, " %suser_id = ?", pfx);
    mf_sql_bind_i64(qb, user_id);

    if (ledger_id > 0) {
        mf_sql_appendf(qb, " AND (%sledger_id = ? OR %sledger_id = 0)", pfx, pfx);
        mf_sql_bind_i64(qb, ledger_id);
    }
    if (category && category[0]) {
        mf_sql_appendf(qb, " AND %scategory = ?", pfx);
        mf_sql_bind_str(qb, category);
    }
}

int
mf_notification_repo_create(void* pool, const mf_notification_t* n, int64_t* out_id)
{
    if (out_id) {
        *out_id = 0;
    }
    if (!pool || !n || n->user_id <= 0 || !n->title[0]) {
        return -1;
    }

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             uid_s[32], lid_s[32];
    fmt_i64(n->user_id, uid_s);
    fmt_i64(n->ledger_id > 0 ? n->ledger_id : 0, lid_s);

    const char* cat = n->category[0] ? n->category : "system";
    const char* sev = n->severity[0] ? n->severity : "info";
    const char* body = n->content ? n->content : "";

    if (n->dedup_key[0]) {
        csilk_json_t* existing = csilk_db_query_param_json(
            db,
            "SELECT id FROM notifications WHERE user_id = ? AND dedup_key = ? LIMIT 1",
            (const char*[]){uid_s, n->dedup_key, NULL});
        if (!existing) {
            return -1;
        }
        if (csilk_json_array_size(existing) > 0) {
            if (out_id) {
                *out_id = db_get_int(csilk_json_array_get(existing, 0), "id");
            }
            csilk_json_free(existing);
            return 1;
        }
        csilk_json_free(existing);

        csilk_json_t* ins = csilk_db_query_param_json(
            db,
            "INSERT INTO notifications "
            "(user_id, ledger_id, category, severity, title, content, action_url, dedup_key) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(user_id, dedup_key) WHERE dedup_key != '' DO NOTHING "
            "RETURNING id",
            (const char*[]){uid_s,
                            lid_s,
                            cat,
                            sev,
                            n->title,
                            body,
                            n->action_url,
                            n->dedup_key,
                            NULL});
        if (!ins) {
            return -1;
        }
        if (csilk_json_array_size(ins) > 0) {
            if (out_id) {
                *out_id = db_get_int(csilk_json_array_get(ins, 0), "id");
            }
            csilk_json_free(ins);
            return 0;
        }
        csilk_json_free(ins);

        csilk_json_t* dup = csilk_db_query_param_json(
            db,
            "SELECT id FROM notifications WHERE user_id = ? AND dedup_key = ? LIMIT 1",
            (const char*[]){uid_s, n->dedup_key, NULL});
        if (dup) {
            if (csilk_json_array_size(dup) > 0 && out_id) {
                *out_id = db_get_int(csilk_json_array_get(dup, 0), "id");
            }
            csilk_json_free(dup);
        }
        return 1;
    }

    csilk_json_t* ins = csilk_db_query_param_json(
        db,
        "INSERT INTO notifications "
        "(user_id, ledger_id, category, severity, title, content, action_url, dedup_key) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, '') RETURNING id",
        (const char*[]){uid_s, lid_s, cat, sev, n->title, body, n->action_url, NULL});
    if (!ins) {
        return -1;
    }
    int64_t new_id = 0;
    if (csilk_json_array_size(ins) > 0) {
        new_id = db_get_int(csilk_json_array_get(ins, 0), "id");
    }
    csilk_json_free(ins);
    if (new_id <= 0) {
        return -1;
    }
    if (out_id) {
        *out_id = new_id;
    }
    return 0;
}

void*
mf_notification_repo_list_paged(void*       pool,
                                int64_t     user_id,
                                int64_t     ledger_id,
                                const char* category,
                                bool        unread_only,
                                int64_t     page,
                                int64_t     page_size,
                                int64_t*    out_total)
{
    if (out_total) {
        *out_total = 0;
    }
    if (!pool || user_id <= 0) {
        return csilk_json_array();
    }
    if (page < 1) {
        page = 1;
    }
    if (page_size < 1) {
        page_size = 20;
    }
    if (page_size > 100) {
        page_size = 100;
    }
    int64_t offset = (page - 1) * page_size;

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;

    char             csql[512];
    mf_sql_builder_t cqb;
    mf_sql_init(&cqb, csql, sizeof(csql));
    mf_sql_append(&cqb, "SELECT COUNT(*) AS cnt FROM notifications n WHERE");
    append_scope_filters(&cqb, user_id, ledger_id, category, "n.");
    if (unread_only) {
        mf_sql_append(&cqb, " AND n.is_read = 0");
    }
    if (!mf_sql_ok(&cqb)) {
        return csilk_json_array();
    }

    csilk_json_t* crows = csilk_db_query_param_json(db, mf_sql_str(&cqb), mf_sql_params(&cqb));
    if (crows && csilk_json_array_size(crows) > 0 && out_total) {
        *out_total = db_get_int(csilk_json_array_get(crows, 0), "cnt");
    }
    if (crows) {
        csilk_json_free(crows);
    }

    char             lsql[1024];
    mf_sql_builder_t lqb;
    mf_sql_init(&lqb, lsql, sizeof(lsql));
    mf_sql_append(&lqb,
                  "SELECT n.id, n.user_id, n.ledger_id, COALESCE(l.name, '') AS ledger_name, "
                  "n.category, n.severity, n.title, n.content, n.action_url, "
                  "n.is_read, n.read_at, n.created_at "
                  "FROM notifications n "
                  "LEFT JOIN ledgers l ON l.id = n.ledger_id "
                  "WHERE");
    append_scope_filters(&lqb, user_id, ledger_id, category, "n.");
    if (unread_only) {
        mf_sql_append(&lqb, " AND n.is_read = 0");
    }
    mf_sql_append(&lqb, " ORDER BY n.created_at DESC, n.id DESC LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&lqb, page_size);
    mf_sql_bind_i64(&lqb, offset);
    if (!mf_sql_ok(&lqb)) {
        return csilk_json_array();
    }

    csilk_json_t* rows = csilk_db_query_param_json(db, mf_sql_str(&lqb), mf_sql_params(&lqb));
    return rows ? rows : csilk_json_array();
}

int64_t
mf_notification_repo_unread_count(void* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return 0;
    }
    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             sql[256];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "SELECT COUNT(*) AS cnt FROM notifications WHERE");
    append_scope_filters(&qb, user_id, ledger_id, NULL, "");
    mf_sql_append(&qb, " AND is_read = 0");
    if (!mf_sql_ok(&qb)) {
        return 0;
    }
    csilk_json_t* rows = csilk_db_query_param_json(db, mf_sql_str(&qb), mf_sql_params(&qb));
    int64_t       cnt = 0;
    if (rows && csilk_json_array_size(rows) > 0) {
        cnt = db_get_int(csilk_json_array_get(rows, 0), "cnt");
    }
    if (rows) {
        csilk_json_free(rows);
    }
    return cnt;
}

int
mf_notification_repo_mark_read(void* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             id_s[32], uid_s[32];
    fmt_i64(id, id_s);
    fmt_i64(user_id, uid_s);

    csilk_json_t* chk = csilk_db_query_param_json(
        db,
        "SELECT id, is_read FROM notifications WHERE id = ? AND user_id = ? LIMIT 1",
        (const char*[]){id_s, uid_s, NULL});
    if (!chk) {
        return -1;
    }
    if (csilk_json_array_size(chk) == 0) {
        csilk_json_free(chk);
        return 1;
    }
    int64_t already = db_get_int(csilk_json_array_get(chk, 0), "is_read");
    csilk_json_free(chk);
    if (already != 0) {
        return 0;
    }

    int rc = csilk_db_exec_param(
        db,
        "UPDATE notifications SET is_read = 1, read_at = CURRENT_TIMESTAMP "
        "WHERE id = ? AND user_id = ?",
        (const char*[]){id_s, uid_s, NULL});
    return (rc == 0) ? 0 : -1;
}

static int
exec_scoped_mutation(csilk_db_pool_t* db,
                     const char*      sql_prefix,
                     const char*      sql_suffix,
                     int64_t          user_id,
                     int64_t          ledger_id,
                     const char*      category,
                     int64_t*         out_affected)
{
    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, sql_prefix);
    append_scope_filters(&qb, user_id, ledger_id, category, "");
    mf_sql_append(&qb, sql_suffix);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_stmt_t* stmt = NULL;
    if (csilk_stmt_prepare(db, mf_sql_str(&qb), &stmt) != 0 || !stmt) {
        return -1;
    }

    /* 参数绑定顺序必须与 append_scope_filters() 占位符保持严格一致 */
    int idx = 1;
    if (csilk_stmt_bind_int64(stmt, idx++, user_id) != 0) {
        csilk_stmt_close(stmt);
        return -1;
    }
    if (ledger_id > 0 && csilk_stmt_bind_int64(stmt, idx++, ledger_id) != 0) {
        csilk_stmt_close(stmt);
        return -1;
    }
    if (category && category[0] && csilk_stmt_bind_text(stmt, idx++, category) != 0) {
        csilk_stmt_close(stmt);
        return -1;
    }

    int64_t affected = 0;
    int     rc = csilk_stmt_execute(stmt, &affected);
    csilk_stmt_close(stmt);
    if (rc != 0) {
        return -1;
    }
    if (out_affected) {
        *out_affected = affected;
    }
    return 0;
}

int
mf_notification_repo_mark_all_read(
    void* pool, int64_t user_id, int64_t ledger_id, const char* category, int64_t* out_affected)
{
    if (out_affected) {
        *out_affected = 0;
    }
    if (!pool || user_id <= 0) {
        return -1;
    }
    return exec_scoped_mutation((csilk_db_pool_t*)pool,
                                "UPDATE notifications SET is_read = 1, read_at = CURRENT_TIMESTAMP WHERE",
                                " AND is_read = 0",
                                user_id,
                                ledger_id,
                                category,
                                out_affected);
}

int
mf_notification_repo_delete(void* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             id_s[32], uid_s[32];
    fmt_i64(id, id_s);
    fmt_i64(user_id, uid_s);

    csilk_json_t* res = csilk_db_query_param_json(
        db,
        "DELETE FROM notifications WHERE id = ? AND user_id = ? RETURNING id",
        (const char*[]){id_s, uid_s, NULL});
    if (!res) {
        return -1;
    }
    int rc = csilk_json_array_size(res) > 0 ? 0 : 1;
    csilk_json_free(res);
    return rc;
}

int
mf_notification_repo_delete_read(
    void* pool, int64_t user_id, int64_t ledger_id, const char* category, int64_t* out_affected)
{
    if (out_affected) {
        *out_affected = 0;
    }
    if (!pool || user_id <= 0) {
        return -1;
    }
    return exec_scoped_mutation((csilk_db_pool_t*)pool,
                                "DELETE FROM notifications WHERE",
                                " AND is_read = 1",
                                user_id,
                                ledger_id,
                                category,
                                out_affected);
}

int
mf_notification_repo_purge_expired(void* pool, int read_days, int unread_days)
{
    if (!pool) {
        return -1;
    }
    if (read_days <= 0) {
        read_days = 30;
    }
    if (unread_days <= 0) {
        unread_days = 90;
    }

    time_t    now = time(NULL);
    time_t    read_t = now - (time_t)read_days * 86400;
    time_t    unread_t = now - (time_t)unread_days * 86400;
    struct tm read_tm, unread_tm;
    gmtime_r(&read_t, &read_tm);
    gmtime_r(&unread_t, &unread_tm);

    char read_cutoff[32], unread_cutoff[32];
    strftime(read_cutoff, sizeof(read_cutoff), "%Y-%m-%d %H:%M:%S", &read_tm);
    strftime(unread_cutoff, sizeof(unread_cutoff), "%Y-%m-%d %H:%M:%S", &unread_tm);

    const char* sql =
        db_is_postgres()
            ? "DELETE FROM notifications WHERE "
              "(is_read = 1 AND created_at < (CAST(? AS timestamp) AT TIME ZONE 'UTC')) OR "
              "(is_read = 0 AND created_at < (CAST(? AS timestamp) AT TIME ZONE 'UTC'))"
            : "DELETE FROM notifications WHERE (is_read = 1 AND created_at < ?) OR "
              "(is_read = 0 AND created_at < ?)";

    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool, sql, (const char*[]){read_cutoff, unread_cutoff, NULL});
}

void*
mf_notification_repo_list_admin_ids(void* pool)
{
    if (!pool) {
        return csilk_json_array();
    }
    csilk_json_t* rows = csilk_db_query_json(
        (csilk_db_pool_t*)pool,
        "SELECT id FROM users WHERE role = 'admin' AND disabled = 0 ORDER BY id ASC LIMIT 50");
    return rows ? rows : csilk_json_array();
}
