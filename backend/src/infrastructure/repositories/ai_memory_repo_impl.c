#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

csilk_json_t*
mf_ai_memory_repo_list(void*       pool,
                       int64_t     user_id,
                       int64_t     ledger_id,
                       bool        include_disabled,
                       const char* kind_filter)
{
    if (!pool || user_id <= 0) {
        return csilk_json_array();
    }
    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             uid_s[32], lid_s[32];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);

    const char* params[5] = {NULL};
    int         pi = 0;
    char        sql[768];
    size_t      off = 0;

    off += (size_t)snprintf(
        sql + off,
        sizeof(sql) - off,
        "SELECT id, user_id, ledger_id, kind, memory_key, title, content, source, "
        "pinned, enabled, created_at, updated_at "
        "FROM ai_user_memories WHERE user_id = ? ");
    params[pi++] = uid_s;

    if (ledger_id > 0) {
        off += (size_t)snprintf(sql + off, sizeof(sql) - off, "AND ledger_id IN (0, ?) ");
        params[pi++] = lid_s;
    }
    if (!include_disabled) {
        off += (size_t)snprintf(sql + off, sizeof(sql) - off, "AND enabled = 1 ");
    }
    if (kind_filter && kind_filter[0] && is_valid_kind(kind_filter)) {
        off += (size_t)snprintf(sql + off, sizeof(sql) - off, "AND kind = ? ");
        params[pi++] = kind_filter;
    }
    snprintf(sql + off,
             sizeof(sql) - off,
             "ORDER BY pinned DESC, updated_at DESC, id DESC");
    params[pi] = NULL;

    csilk_json_t* rows = csilk_db_query_param_json(db, sql, params);
    return rows ? rows : csilk_json_array();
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
        "SELECT id, user_id, ledger_id, kind, memory_key, title, content, source, "
        "pinned, enabled, created_at, updated_at "
        "FROM ai_user_memories WHERE id = ? AND user_id = ?",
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
    if (!pool || user_id <= 0 || !is_valid_kind(kind) || !memory_key || !memory_key[0] ||
        !content || !content[0]) {
        return -1;
    }
    if (ledger_id < 0) {
        ledger_id = 0;
    }
    const char* eff_source = (source && strcmp(source, "ai") == 0) ? "ai" : "user";
    const char* eff_title = title ? title : "";
    int         eff_pinned = pinned ? 1 : 0;
    int         eff_enabled = enabled ? 1 : 0;

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    char             uid_s[32], lid_s[32], pin_s[16], en_s[16];
    fmt_i64(user_id, uid_s);
    fmt_i64(ledger_id, lid_s);
    snprintf(pin_s, sizeof(pin_s), "%d", eff_pinned);
    snprintf(en_s, sizeof(en_s), "%d", eff_enabled);

    db_tx_scope_t scope;
    if (db_tx_scope_begin(db, "ai_memory_upsert", &scope) != 0) {
        return -1;
    }

    csilk_json_t* existing = csilk_db_query_param_json(
        db,
        "SELECT id FROM ai_user_memories WHERE user_id = ? AND ledger_id = ? AND memory_key = ?",
        (const char*[]){uid_s, lid_s, memory_key, NULL});
    int64_t existing_id = 0;
    if (existing) {
        if (csilk_json_array_size(existing) > 0) {
            existing_id = db_get_int(csilk_json_array_get(existing, 0), "id");
        }
        csilk_json_free(existing);
    }

    int rc = 0;
    if (existing_id > 0) {
        char id_s[32];
        fmt_i64(existing_id, id_s);
        rc = csilk_db_exec_param(
            db,
            "UPDATE ai_user_memories SET kind = ?, title = ?, content = ?, source = ?, "
            "pinned = ?, enabled = ?, updated_at = CURRENT_TIMESTAMP "
            "WHERE id = ? AND user_id = ?",
            (const char*[]){kind, eff_title, content, eff_source, pin_s, en_s, id_s, uid_s, NULL});
        if (rc == 0 && out_id) {
            *out_id = existing_id;
        }
    } else {
        csilk_json_t* ins = csilk_db_query_param_json(
            db,
            "INSERT INTO ai_user_memories "
            "(user_id, ledger_id, kind, memory_key, title, content, source, pinned, enabled) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING id",
            (const char*[]){
                uid_s, lid_s, kind, memory_key, eff_title, content, eff_source, pin_s, en_s, NULL});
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
mf_ai_memory_repo_update(void*       pool,
                         int64_t     user_id,
                         int64_t     id,
                         const char* kind,
                         const char* title,
                         const char* content,
                         int         pinned,
                         int         enabled)
{
    if (!pool || user_id <= 0 || id <= 0) {
        return -1;
    }
    csilk_json_t* cur = mf_ai_memory_repo_get(pool, user_id, id);
    if (!cur) {
        return -1;
    }

    const char* cur_kind = csilk_json_get_string(cur, "kind");
    const char* cur_title = csilk_json_get_string(cur, "title");
    const char* cur_content = csilk_json_get_string(cur, "content");
    int64_t     cur_pinned = db_get_int(cur, "pinned");
    int64_t     cur_enabled = db_get_int(cur, "enabled");

    const char* next_kind = (kind && kind[0]) ? kind : (cur_kind ? cur_kind : "fact");
    if (!is_valid_kind(next_kind)) {
        csilk_json_free(cur);
        return -1;
    }
    const char* next_title = title ? title : (cur_title ? cur_title : "");
    const char* next_content = (content && content[0]) ? content : (cur_content ? cur_content : "");
    int         next_pinned = (pinned >= 0) ? (pinned ? 1 : 0) : (cur_pinned ? 1 : 0);
    int         next_enabled = (enabled >= 0) ? (enabled ? 1 : 0) : (cur_enabled ? 1 : 0);

    char pin_s[16], en_s[16], id_s[32], uid_s[32];
    snprintf(pin_s, sizeof(pin_s), "%d", next_pinned);
    snprintf(en_s, sizeof(en_s), "%d", next_enabled);
    fmt_i64(id, id_s);
    fmt_i64(user_id, uid_s);

    int rc = csilk_db_exec_param(
        (csilk_db_pool_t*)pool,
        "UPDATE ai_user_memories SET kind = ?, title = ?, content = ?, "
        "pinned = ?, enabled = ?, updated_at = CURRENT_TIMESTAMP "
        "WHERE id = ? AND user_id = ?",
        (const char*[]){next_kind, next_title, next_content, pin_s, en_s, id_s, uid_s, NULL});
    csilk_json_free(cur);
    return rc;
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
mf_ai_memory_repo_delete_by_key(void*       pool,
                                int64_t     user_id,
                                int64_t     ledger_id,
                                const char* memory_key,
                                int64_t*    out_deleted_id)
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
        return 0;
    }
    char uid_s[32];
    fmt_i64(user_id, uid_s);
    csilk_json_t* rows = csilk_db_query_param_json(
        (csilk_db_pool_t*)pool,
        "SELECT COUNT(*) AS cnt FROM ai_user_memories WHERE user_id = ?",
        (const char*[]){uid_s, NULL});
    int64_t cnt = 0;
    if (rows) {
        if (csilk_json_array_size(rows) > 0) {
            cnt = db_get_int(csilk_json_array_get(rows, 0), "cnt");
        }
        csilk_json_free(rows);
    }
    return cnt;
}
