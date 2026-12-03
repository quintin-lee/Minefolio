#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MEMORY_SELECT_COLS                                                                         \
    "SELECT id, user_id, ledger_id, kind, memory_key, title, content, source, "                    \
    "pinned, enabled, status, locked, expires_at, source_session_id, hit_count, "                  \
    "last_hit_at, embedding_model, embedding_dim, linked_entity_type, linked_entity_id, "          \
    "stale_reason, created_at, updated_at "

static void
fmt_i64(int64_t v, char out[static 32])
{
    snprintf(out, 32, "%lld", (long long)v);
}

static bool
is_valid_kind(const char* kind)
{
    return kind && (strcmp(kind, "profile") == 0 || strcmp(kind, "preference") == 0 ||
                    strcmp(kind, "rule") == 0 || strcmp(kind, "fact") == 0);
}

static bool
is_valid_status(const char* status)
{
    return status && (strcmp(status, "active") == 0 || strcmp(status, "candidate") == 0 ||
                      strcmp(status, "archived") == 0);
}

static void
local_today_str(char out[static 16])
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    snprintf(out,
             16,
             "%04d-%02d-%02d",
             tm_now.tm_year + 1900,
             tm_now.tm_mon + 1,
             tm_now.tm_mday);
}

csilk_json_t*
mf_ai_memory_repo_list_ex(void*       pool,
                          int64_t     user_id,
                          int64_t     ledger_id,
                          bool        include_disabled,
                          bool        include_expired,
                          const char* kind_filter,
                          const char* status_filter,
                          const char* source_filter)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, MEMORY_SELECT_COLS "FROM ai_user_memories WHERE user_id = ? ");
    mf_sql_bind_i64(&qb, user_id);

    if (ledger_id > 0) {
        mf_sql_append(&qb, "AND ledger_id IN (0, ?) ");
        mf_sql_bind_i64(&qb, ledger_id);
    }
    if (!include_disabled) {
        mf_sql_append(&qb, "AND enabled = 1 ");
    }
    if (!include_expired) {
        char today[16];
        local_today_str(today);
        mf_sql_append(&qb, "AND (expires_at IS NULL OR expires_at = '' OR expires_at >= ?) ");
        mf_sql_bind_str_copy(&qb, today);
    }
    if (kind_filter && kind_filter[0] && is_valid_kind(kind_filter)) {
        mf_sql_append(&qb, "AND kind = ? ");
        mf_sql_bind_str(&qb, kind_filter);
    }
    if (status_filter && status_filter[0] && strcmp(status_filter, "all") != 0 &&
        is_valid_status(status_filter)) {
        mf_sql_append(&qb, "AND status = ? ");
        mf_sql_bind_str(&qb, status_filter);
    }
    if (source_filter && (strcmp(source_filter, "ai") == 0 || strcmp(source_filter, "user") == 0)) {
        mf_sql_append(&qb, "AND source = ? ");
        mf_sql_bind_str(&qb, source_filter);
    }
    mf_sql_append(&qb, "ORDER BY pinned DESC, updated_at DESC, id DESC");
    if (!mf_sql_ok(&qb)) {
        return NULL;
    }

    return csilk_db_query_param_json(db, mf_sql_str(&qb), mf_sql_params(&qb));
}

csilk_json_t*
mf_ai_memory_repo_list(
    void* pool, int64_t user_id, int64_t ledger_id, bool include_disabled, const char* kind_filter)
{
    return mf_ai_memory_repo_list_ex(
        pool, user_id, ledger_id, include_disabled, true, kind_filter, "active", NULL);
}

csilk_json_t*
mf_ai_memory_repo_get(void* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return NULL;
    }
    char uid_s[32], id_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(id, id_s);
    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        MEMORY_SELECT_COLS "FROM ai_user_memories WHERE id = ? AND user_id = ?",
        (const char*[]){id_s, uid_s, NULL});
    if (!rows || !csilk_json_is_array(rows) || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return NULL;
    }
    csilk_json_t* copy = csilk_json_copy(csilk_json_array_get(rows, 0));
    csilk_json_free(rows);
    return copy;
}

csilk_json_t*
mf_ai_memory_repo_find_by_key(void*       pool,
                              int64_t     user_id,
                              int64_t     ledger_id,
                              const char* memory_key)
{
    if (!pool || user_id <= 0 || !memory_key || !memory_key[0]) {
        return NULL;
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }
    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        MEMORY_SELECT_COLS "FROM ai_user_memories WHERE user_id = ? AND ledger_id = ? AND memory_key = ?",
        (const char*[]){uid_s, lid_s, memory_key, NULL});
    if (!rows || !csilk_json_is_array(rows) || csilk_json_array_size(rows) == 0) {
        if (rows) {
            csilk_json_free(rows);
        }
        return NULL;
    }
    csilk_json_t* copy = csilk_json_copy(csilk_json_array_get(rows, 0));
    csilk_json_free(rows);
    return copy;
}

int
mf_ai_memory_repo_upsert_ex(void*       pool,
                            int64_t     user_id,
                            int64_t     ledger_id,
                            const char* kind,
                            const char* memory_key,
                            const char* title,
                            const char* content,
                            const char* source,
                            int         pinned,
                            int         enabled,
                            const char* status,
                            int         locked,
                            const char* expires_at,
                            int64_t     source_session_id,
                            int64_t*    out_id)
{
    if (!pool || user_id <= 0 || !is_valid_kind(kind) || !memory_key || !memory_key[0] ||
        !content || !content[0]) {
        return -1;
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }
    const char* eff_source = (source && strcmp(source, "ai") == 0) ? "ai" : "user";
    const char* eff_title = title ? title : "";
    const char* eff_status = (status && is_valid_status(status)) ? status : "active";
    const char* eff_exp = (expires_at && expires_at[0]) ? expires_at : "";
    int         override_pin = (pinned >= 0) ? 1 : 0;
    int         eff_pinned = (pinned > 0) ? 1 : 0;
    int         eff_enabled = enabled ? 1 : 0;
    int         eff_locked = locked ? 1 : 0;
    int64_t     eff_sid = (source_session_id > 0) ? source_session_id : 0;

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             uid_s[32], lid_s[32], pin_s[16], ovp_s[16], en_s[16], lck_s[16], sid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    fmt_i64(eff_sid, sid_s);
    snprintf(pin_s, sizeof(pin_s), "%d", eff_pinned);
    snprintf(ovp_s, sizeof(ovp_s), "%d", override_pin);
    snprintf(en_s, sizeof(en_s), "%d", eff_enabled);
    snprintf(lck_s, sizeof(lck_s), "%d", eff_locked);

    db_tx_scope_t scope;
    if (db_tx_scope_begin(db, "ai_memory_upsert", &scope) != 0) {
        return -1;
    }

    csilk_json_t* ins = csilk_db_query_param_json(
        db,
        "INSERT INTO ai_user_memories "
        "(user_id, ledger_id, kind, memory_key, title, content, source, pinned, enabled, "
        "status, locked, expires_at, source_session_id) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, NULLIF(?, ''), ?) "
        "ON CONFLICT(user_id, ledger_id, memory_key) DO UPDATE SET "
        "kind = EXCLUDED.kind, title = EXCLUDED.title, content = EXCLUDED.content, "
        "source = EXCLUDED.source, "
        "pinned = CASE WHEN ? = '1' THEN EXCLUDED.pinned ELSE ai_user_memories.pinned END, "
        "enabled = EXCLUDED.enabled, "
        "status = EXCLUDED.status, "
        "locked = CASE WHEN EXCLUDED.locked = 1 THEN 1 ELSE ai_user_memories.locked END, "
        "expires_at = EXCLUDED.expires_at, "
        "source_session_id = CASE WHEN EXCLUDED.source_session_id > 0 "
        "THEN EXCLUDED.source_session_id ELSE ai_user_memories.source_session_id END, "
        "updated_at = CURRENT_TIMESTAMP "
        "RETURNING id",
        (const char*[]){uid_s,
                        lid_s,
                        kind,
                        memory_key,
                        eff_title,
                        content,
                        eff_source,
                        pin_s,
                        en_s,
                        eff_status,
                        lck_s,
                        eff_exp,
                        sid_s,
                        ovp_s,
                        NULL});
    int     rc = 0;
    int64_t new_id = 0;
    if (ins) {
        if (csilk_json_array_size(ins) > 0) {
            new_id = db_get_int(csilk_json_array_get(ins, 0), "id");
        }
        csilk_json_free(ins);
    }
    if (new_id <= 0) {
        rc = -1;
    } else if (out_id) {
        *out_id = new_id;
    }

    if (rc != 0) {
        db_tx_scope_rollback(db, &scope);
        return -1;
    }
    if (db_tx_scope_commit(db, &scope) != 0) {
        db_tx_scope_rollback(db, &scope);
        return -1;
    }
    return 0;
}

int
mf_ai_memory_repo_upsert(void*       pool,
                         int64_t     user_id,
                         int64_t     ledger_id,
                         const char* kind,
                         const char* memory_key,
                         const char* title,
                         const char* content,
                         const char* source,
                         int         pinned,
                         int         enabled,
                         int64_t*    out_id)
{
    return mf_ai_memory_repo_upsert_ex(pool,
                                       user_id,
                                       ledger_id,
                                       kind,
                                       memory_key,
                                       title,
                                       content,
                                       source,
                                       pinned,
                                       enabled,
                                       "active",
                                       0,
                                       NULL,
                                       0,
                                       out_id);
}

int
mf_ai_memory_repo_update_ex(void*       pool,
                            int64_t     user_id,
                            int64_t     id,
                            int64_t     ledger_id,
                            const char* kind,
                            const char* title,
                            const char* content,
                            int         pinned,
                            int         enabled,
                            int         locked,
                            const char* status,
                            const char* expires_at,
                            bool        clear_expires_at)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    csilk_json_t* cur = mf_ai_memory_repo_get(pool, user_id, id);
    if (!cur) {
        return -1;
    }

    int64_t     cur_lid = db_get_int(cur, "ledger_id");
    const char* cur_kind = csilk_json_get_string(cur, "kind");
    const char* cur_title = csilk_json_get_string(cur, "title");
    const char* cur_content = csilk_json_get_string(cur, "content");
    const char* cur_status = csilk_json_get_string(cur, "status");
    const char* cur_exp = csilk_json_get_string(cur, "expires_at");
    int64_t     cur_pinned = db_get_int(cur, "pinned");
    int64_t     cur_enabled = db_get_int(cur, "enabled");
    int64_t     cur_locked = db_get_int(cur, "locked");

    int64_t     next_lid = (ledger_id >= 0) ? ledger_id : cur_lid;
    const char* next_kind = (kind && kind[0]) ? kind : (cur_kind ? cur_kind : "fact");
    if (!is_valid_kind(next_kind)) {
        csilk_json_free(cur);
        return -1;
    }
    const char* next_status = (status && status[0]) ? status : (cur_status ? cur_status : "active");
    if (!is_valid_status(next_status)) {
        csilk_json_free(cur);
        return -1;
    }
    const char* next_title = title ? title : (cur_title ? cur_title : "");
    const char* next_content = (content && content[0]) ? content : (cur_content ? cur_content : "");
    int         next_pinned = (pinned >= 0) ? (pinned ? 1 : 0) : (cur_pinned ? 1 : 0);
    int         next_enabled = (enabled >= 0) ? (enabled ? 1 : 0) : (cur_enabled ? 1 : 0);
    int         next_locked = (locked >= 0) ? (locked ? 1 : 0) : (cur_locked ? 1 : 0);

    char next_exp_buf[64] = {0};
    if (!clear_expires_at) {
        if (expires_at) {
            snprintf(next_exp_buf, sizeof(next_exp_buf), "%s", expires_at);
        } else if (cur_exp) {
            snprintf(next_exp_buf, sizeof(next_exp_buf), "%s", cur_exp);
        }
    }

    char lid_s[32], pin_s[16], en_s[16], lck_s[16], id_s[32], uid_s[32];
    fmt_i64(next_lid, lid_s);
    snprintf(pin_s, sizeof(pin_s), "%d", next_pinned);
    snprintf(en_s, sizeof(en_s), "%d", next_enabled);
    snprintf(lck_s, sizeof(lck_s), "%d", next_locked);
    fmt_i64(id, id_s);
    fmt_i64(user_id, uid_s);

    int rc = csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "UPDATE ai_user_memories SET ledger_id = ?, kind = ?, title = ?, content = ?, "
        "pinned = ?, enabled = ?, locked = ?, status = ?, expires_at = NULLIF(?, ''), "
        "updated_at = CURRENT_TIMESTAMP "
        "WHERE id = ? AND user_id = ?",
        (const char*[]){lid_s,
                        next_kind,
                        next_title,
                        next_content,
                        pin_s,
                        en_s,
                        lck_s,
                        next_status,
                        next_exp_buf,
                        id_s,
                        uid_s,
                        NULL});
    csilk_json_free(cur);
    return rc;
}

int
mf_ai_memory_repo_update(void*       pool,
                         int64_t     user_id,
                         int64_t     id,
                         const char* kind,
                         const char* title,
                         const char* content,
                         int         pinned,
                         int         enabled)
{
    return mf_ai_memory_repo_update_ex(
        pool, user_id, id, -1, kind, title, content, pinned, enabled, -1, NULL, NULL, false);
}

int
mf_ai_memory_repo_delete(void* pool, int64_t user_id, int64_t id)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    char uid_s[32], id_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(id, id_s);
    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "DELETE FROM ai_user_memories WHERE id = ? AND user_id = ? RETURNING id",
        (const char*[]){id_s, uid_s, NULL});
    if (!res) {
        return -1;
    }
    int deleted = csilk_json_array_size(res) > 0 ? 0 : -1;
    csilk_json_free(res);
    return deleted;
}

int
mf_ai_memory_repo_delete_by_key(
    void* pool, int64_t user_id, int64_t ledger_id, const char* memory_key, int64_t* out_deleted_id)
{
    if (!pool || user_id <= 0 || !memory_key || !memory_key[0]) {
        return -1;
    }
    char uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id < 0 ? 0 : ledger_id, lid_s);

    csilk_json_t* res = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "DELETE FROM ai_user_memories WHERE user_id = ? AND ledger_id = ? AND memory_key = ? "
        "RETURNING id",
        (const char*[]){uid_s, lid_s, memory_key, NULL});
    if (!res) {
        return -1;
    }
    int64_t did = 0;
    if (csilk_json_array_size(res) > 0) {
        did = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    csilk_json_free(res);
    if (out_deleted_id) {
        *out_deleted_id = did;
    }
    return did > 0 ? 0 : -1;
}

int64_t
mf_ai_memory_repo_count(void* pool, int64_t user_id)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    char uid_s[32];
    fmt_i64(user_id, uid_s);
    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT COUNT(*) AS cnt FROM ai_user_memories WHERE user_id = ? AND status != 'archived'",
        (const char*[]){uid_s, NULL});
    if (!rows) {
        return -1;
    }
    int64_t cnt = 0;
    if (csilk_json_array_size(rows) > 0) {
        cnt = db_get_int(csilk_json_array_get(rows, 0), "cnt");
    }
    csilk_json_free(rows);
    return cnt;
}

int
mf_ai_memory_repo_record_hits(void* pool, int64_t user_id, const int64_t* ids, size_t count)
{
    if (!pool || user_id <= 0 || !ids || count == 0) {
        return 0;
    }
    size_t n = count > 32 ? 32 : count;
    char   sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "UPDATE ai_user_memories SET hit_count = hit_count + 1, "
                  "last_hit_at = CURRENT_TIMESTAMP WHERE user_id = ? AND id IN ");
    mf_sql_bind_i64(&qb, user_id);
    mf_sql_append_in_i64(&qb, ids, (int)n);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    return csilk_db_exec_param((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}

int
mf_ai_memory_repo_mark_embedded(void* pool, int64_t memory_id, const char* model, int dim)
{
    if (!pool || memory_id <= 0) {
        return -1;
    }
    char id_s[32], dim_s[16];
    fmt_i64(memory_id, id_s);
    snprintf(dim_s, sizeof(dim_s), "%d", dim > 0 ? dim : 0);
    return csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "UPDATE ai_user_memories SET embedding_model = ?, embedding_dim = ? WHERE id = ?",
        (const char*[]){model ? model : "", dim_s, id_s, NULL});
}

int
mf_ai_memory_repo_vector_stats_ex(void*    pool,
                                  int64_t  user_id,
                                  int64_t* out_active,
                                  int64_t* out_indexed,
                                  int64_t* out_pending_outbox,
                                  int64_t* out_failed_outbox)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    char uid_s[32];
    fmt_i64(user_id, uid_s);

    if (out_active || out_indexed) {
        csilk_json_t* r1 = csilk_db_query_param_json(
            (csilk_db_pool_t*)pool,
            "SELECT COUNT(*) AS total_cnt, "
            "SUM(CASE WHEN embedding_dim > 0 THEN 1 ELSE 0 END) AS idx_cnt "
            "FROM ai_user_memories WHERE user_id = ? AND enabled = 1 AND status = 'active'",
            (const char*[]){uid_s, NULL});
        if (r1 && csilk_json_array_size(r1) > 0) {
            const csilk_json_t* row = csilk_json_array_get(r1, 0);
            if (out_active) {
                *out_active = db_get_int(row, "total_cnt");
            }
            if (out_indexed) {
                *out_indexed = db_get_int(row, "idx_cnt");
            }
        }
        if (r1) {
            csilk_json_free(r1);
        }
    }

    if (out_pending_outbox || out_failed_outbox) {
        if (out_pending_outbox) {
            *out_pending_outbox = 0;
        }
        if (out_failed_outbox) {
            *out_failed_outbox = 0;
        }
        csilk_json_t* r2 = csilk_db_query_param_json(
            (csilk_db_pool_t*)pool,
            "SELECT SUM(CASE WHEN attempts < 5 THEN 1 ELSE 0 END) AS pending_cnt, "
            "SUM(CASE WHEN attempts >= 5 THEN 1 ELSE 0 END) AS failed_cnt "
            "FROM ai_memory_sync_outbox WHERE user_id = ?",
            (const char*[]){uid_s, NULL});
        if (r2 && csilk_json_array_size(r2) > 0) {
            const csilk_json_t* row = csilk_json_array_get(r2, 0);
            if (out_pending_outbox) {
                *out_pending_outbox = db_get_int(row, "pending_cnt");
            }
            if (out_failed_outbox) {
                *out_failed_outbox = db_get_int(row, "failed_cnt");
            }
        }
        if (r2) {
            csilk_json_free(r2);
        }
    }
    return 0;
}

int
mf_ai_memory_repo_vector_stats(void*    pool,
                               int64_t  user_id,
                               int64_t* out_active,
                               int64_t* out_indexed,
                               int64_t* out_pending_outbox)
{
    return mf_ai_memory_repo_vector_stats_ex(
        pool, user_id, out_active, out_indexed, out_pending_outbox, NULL);
}

int
mf_ai_memory_repo_last_embedded_dim(void* pool, int64_t user_id)
{
    if (!pool || user_id <= 0) {
        return 0;
    }
    char uid_s[32];
    fmt_i64(user_id, uid_s);
    csilk_json_t* r = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT COALESCE(MAX(embedding_dim), 0) AS max_dim "
        "FROM ai_user_memories WHERE user_id = ? AND status = 'active' AND embedding_dim > 0",
        (const char*[]){uid_s, NULL});
    int dim = 0;
    if (r && csilk_json_array_size(r) > 0) {
        dim = (int)db_get_int(csilk_json_array_get(r, 0), "max_dim");
    }
    if (r) {
        csilk_json_free(r);
    }
    return dim;
}

int
mf_ai_memory_repo_archive_expired(void*    pool,
                                  int64_t* out_user_ids,
                                  int64_t* out_mem_ids,
                                  size_t   max_rows,
                                  size_t*  out_cnt)
{
    if (out_cnt) {
        *out_cnt = 0;
    }
    if (!pool || max_rows == 0) {
        return -1;
    }
    char today[16];
    local_today_str(today);
    char lim_s[16];
    snprintf(lim_s, sizeof(lim_s), "%zu", max_rows > 64 ? 64 : max_rows);

    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT id, user_id FROM ai_user_memories "
        "WHERE status = 'active' AND expires_at IS NOT NULL AND expires_at != '' "
        "AND expires_at < ? LIMIT ?",
        (const char*[]){today, lim_s, NULL});
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return 0;
    }
    size_t n = csilk_json_array_size(rows);
    if (n == 0) {
        csilk_json_free(rows);
        return 0;
    }
    int64_t ids[64];
    size_t  cnt = 0;
    for (size_t i = 0; i < n && cnt < 64 && cnt < max_rows; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        int64_t             mid = r ? db_get_int(r, "id") : 0;
        int64_t             uid = r ? db_get_int(r, "user_id") : 0;
        if (mid > 0 && uid > 0) {
            ids[cnt] = mid;
            if (out_mem_ids) {
                out_mem_ids[cnt] = mid;
            }
            if (out_user_ids) {
                out_user_ids[cnt] = uid;
            }
            cnt++;
        }
    }
    csilk_json_free(rows);
    if (cnt == 0) {
        return 0;
    }
    char             sql[1024];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(
        &qb, "UPDATE ai_user_memories SET status = 'archived', updated_at = CURRENT_TIMESTAMP WHERE id IN ");
    mf_sql_append_in_i64(&qb, ids, (int)cnt);
    if (!mf_sql_ok(&qb) ||
        csilk_db_exec_param((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb)) != 0) {
        return -1;
    }
    if (out_cnt) {
        *out_cnt = cnt;
    }
    return 0;
}

int
mf_ai_memory_repo_status_counts(void*    pool,
                                int64_t  user_id,
                                int64_t  ledger_id,
                                int64_t* out_active,
                                int64_t* out_candidate,
                                int64_t* out_archived)
{
    if (out_active) {
        *out_active = 0;
    }
    if (out_candidate) {
        *out_candidate = 0;
    }
    if (out_archived) {
        *out_archived = 0;
    }
    if (!pool || user_id <= 0) {
        return -1;
    }

    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb,
                  "SELECT "
                  "COALESCE(SUM(CASE WHEN status = 'active' THEN 1 ELSE 0 END), 0) AS active_cnt, "
                  "COALESCE(SUM(CASE WHEN status = 'candidate' THEN 1 ELSE 0 END), 0) AS "
                  "candidate_cnt, "
                  "COALESCE(SUM(CASE WHEN status = 'archived' THEN 1 ELSE 0 END), 0) AS "
                  "archived_cnt "
                  "FROM ai_user_memories WHERE user_id = ? ");
    mf_sql_bind_i64(&qb, user_id);
    if (ledger_id > 0) {
        mf_sql_append(&qb, "AND ledger_id IN (0, ?) ");
        mf_sql_bind_i64(&qb, ledger_id);
    }
    if (!mf_sql_ok(&qb)) {
        return -1;
    }

    csilk_json_t* rows =
        csilk_db_query_param_json((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
    if (!rows) {
        return -1;
    }
    if (csilk_json_array_size(rows) > 0) {
        const csilk_json_t* row = csilk_json_array_get(rows, 0);
        if (out_active) {
            *out_active = db_get_int(row, "active_cnt");
        }
        if (out_candidate) {
            *out_candidate = db_get_int(row, "candidate_cnt");
        }
        if (out_archived) {
            *out_archived = db_get_int(row, "archived_cnt");
        }
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_ai_memory_repo_update_link_stale(void*       pool,
                                    int64_t     user_id,
                                    int64_t     id,
                                    bool        update_link,
                                    const char* entity_type,
                                    int64_t     entity_id,
                                    bool        update_stale,
                                    const char* stale_reason)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    if (!update_link && !update_stale) {
        return 0;
    }

    char             sql[512];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "UPDATE ai_user_memories SET ");

    bool first = true;
    if (update_link) {
        const char* et = (entity_type && entity_type[0] && entity_id > 0) ? entity_type : "";
        int64_t     eid = (entity_type && entity_type[0] && entity_id > 0) ? entity_id : 0;
        mf_sql_append(&qb, "linked_entity_type = ?, linked_entity_id = ?");
        mf_sql_bind_str(&qb, et);
        mf_sql_bind_i64(&qb, eid);
        first = false;
    }
    if (update_stale) {
        if (!first) {
            mf_sql_append(&qb, ", ");
        }
        mf_sql_append(&qb, "stale_reason = ?");
        mf_sql_bind_str(&qb, stale_reason ? stale_reason : "");
        first = false;
    }
    if (first) {
        return 0;
    }
    mf_sql_append(&qb, ", updated_at = CURRENT_TIMESTAMP WHERE id = ? AND user_id = ?");
    mf_sql_bind_i64(&qb, id);
    mf_sql_bind_i64(&qb, user_id);
    if (!mf_sql_ok(&qb)) {
        return -1;
    }
    return csilk_db_exec_param((csilk_db_pool_t*)pool, mf_sql_str(&qb), mf_sql_params(&qb));
}
