#include "application/ai/memory_usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/memory_distill.h"
#include "services/ai/memory/memory_ranker.h"
#include "services/ai/memory/memory_sync.h"
#include "services/ai/memory/user_memory.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
set_err_out(int* out_code, char* out_msg, size_t msg_sz, int code, const char* msg)
{
    if (out_code) {
        *out_code = code;
    }
    if (out_msg && msg_sz > 0) {
        snprintf(out_msg, msg_sz, "%s", msg ? msg : "error");
    }
}

static bool
is_valid_date_prefix(const char* s)
{
    if (!s || !s[0]) {
        return true;
    }
    size_t len = strlen(s);
    if (len < 10 || len > 32) {
        return false;
    }
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7) {
            if (s[i] != '-') {
                return false;
            }
        } else if (!isdigit((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

static bool
is_valid_status_val(const char* status)
{
    return status && (strcmp(status, "active") == 0 || strcmp(status, "candidate") == 0 ||
                      strcmp(status, "archived") == 0);
}

static bool
is_valid_entity_type(const char* t)
{
    return !t || !t[0] || strcmp(t, "asset") == 0 || strcmp(t, "account") == 0 ||
           strcmp(t, "category") == 0 || strcmp(t, "ledger") == 0;
}

static csilk_json_t*
build_memory_snapshot(const csilk_json_t* row)
{
    if (!row) {
        return NULL;
    }
    csilk_json_t* snap = csilk_json_object();
    csilk_json_add_int(snap, "id", db_get_int(row, "id"));
    csilk_json_add_int(snap, "ledger_id", db_get_int(row, "ledger_id"));
    csilk_json_add_string(snap, "kind", csilk_json_get_string(row, "kind"));
    csilk_json_add_string(snap, "memory_key", csilk_json_get_string(row, "memory_key"));
    csilk_json_add_string(snap, "title", csilk_json_get_string(row, "title"));
    csilk_json_add_string(snap, "content", csilk_json_get_string(row, "content"));
    csilk_json_add_bool(snap, "pinned", db_get_int(row, "pinned") != 0);
    csilk_json_add_bool(snap, "enabled", db_get_int(row, "enabled") != 0);
    csilk_json_add_bool(snap, "locked", db_get_int(row, "locked") != 0);
    const char* prev_exp = csilk_json_get_string(row, "expires_at");
    csilk_json_add_string(snap, "expires_at", prev_exp ? prev_exp : "");
    return snap;
}

static int
check_ledger_perm(void* pool, int64_t user_id, int64_t ledger_id, bool need_write)
{
    if (ledger_id <= 0) {
        return 0;
    }
    char role[32] = {0};
    if (!ledger_get_user_role((csilk_db_pool_t*)pool, ledger_id, user_id, role, sizeof(role))) {
        return -1;
    }
    if (need_write && strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0) {
        return -1;
    }
    return 0;
}

static char*
serialize_outbox_payload(int64_t     id,
                         int64_t     user_id,
                         int64_t     ledger_id,
                         const char* kind,
                         const char* memory_key,
                         const char* title,
                         const char* content,
                         const char* status,
                         int         pinned,
                         const char* expires_at)
{
    csilk_json_t* obj = csilk_json_object();
    csilk_json_add_int(obj, "id", id);
    csilk_json_add_int(obj, "user_id", user_id);
    csilk_json_add_int(obj, "ledger_id", ledger_id);
    csilk_json_add_string(obj, "kind", kind ? kind : "fact");
    csilk_json_add_string(obj, "memory_key", memory_key ? memory_key : "");
    csilk_json_add_string(obj, "title", title ? title : "");
    csilk_json_add_string(obj, "content", content ? content : "");
    csilk_json_add_string(obj, "status", status ? status : "active");
    csilk_json_add_int(obj, "pinned", pinned ? 1 : 0);
    csilk_json_add_int(obj, "expires_ts", ai_memory_parse_expires_ts(expires_at));
    size_t slen = 0;
    char*  str = csilk_json_serialize(obj, &slen);
    csilk_json_free(obj);
    return str;
}

void
mf_memory_usecase_enqueue_sync_in_tx(void* pool, int64_t user_id, const csilk_json_t* row)
{
    if (!row) {
        return;
    }
    int64_t     mid = db_get_int(row, "id");
    int         enabled = db_get_int(row, "enabled") ? 1 : 0;
    const char* status = csilk_json_get_string(row, "status");
    bool        active = enabled && (!status || strcmp(status, "active") == 0);
    if (active) {
        char* pstr = serialize_outbox_payload(mid,
                                              user_id,
                                              db_get_int(row, "ledger_id"),
                                              csilk_json_get_string(row, "kind"),
                                              csilk_json_get_string(row, "memory_key"),
                                              csilk_json_get_string(row, "title"),
                                              csilk_json_get_string(row, "content"),
                                              status ? status : "active",
                                              (int)db_get_int(row, "pinned"),
                                              csilk_json_get_string(row, "expires_at"));
        if (pstr) {
            (void)mf_ai_memory_outbox_enqueue(pool, user_id, mid, "upsert", pstr);
            free(pstr);
        }
    } else {
        (void)mf_ai_memory_outbox_enqueue(pool, user_id, mid, "delete", "{}");
    }
}

static void
enqueue_memory_sync_in_tx(void* pool, int64_t user_id, const csilk_json_t* row)
{
    mf_memory_usecase_enqueue_sync_in_tx(pool, user_id, row);
}

int
mf_memory_usecase_list(void*          pool,
                       int64_t        user_id,
                       int64_t        ledger_id,
                       const char*    kind,
                       const char*    status,
                       const char*    source,
                       bool           include_disabled,
                       bool           include_expired,
                       csilk_json_t** out_data,
                       int*           out_code,
                       char*          out_msg,
                       size_t         msg_sz)
{
    if (!pool || user_id <= 0 || !out_data) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "参数错误");
        return -1;
    }
    ai_memory_sync_flush_completions(pool);
    ai_memory_distill_flush_pending(pool);

    if (ledger_id > 0 && check_ledger_perm(pool, user_id, ledger_id, false) != 0) {
        set_err_out(out_code, out_msg, msg_sz, 1004, "Forbidden: no access to ledger");
        return -1;
    }
    if (kind && kind[0] && !ai_user_memory_validate_kind(kind)) {
        set_err_out(
            out_code, out_msg, msg_sz, 1002, "invalid kind, expected profile|preference|rule|fact");
        return -1;
    }
    const char* eff_status = (status && status[0]) ? status : "active";
    if (strcmp(eff_status, "all") != 0 && !is_valid_status_val(eff_status)) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "invalid status");
        return -1;
    }

    csilk_json_t* list = mf_ai_memory_repo_list_ex(pool,
                                                   user_id,
                                                   ledger_id,
                                                   include_disabled,
                                                   include_expired,
                                                   kind,
                                                   eff_status,
                                                   source);
    if (!list) {
        set_err_out(out_code, out_msg, msg_sz, 500, "查询长期记忆失败");
        return -1;
    }
    int64_t active_cnt = 0, candidate_cnt = 0, archived_cnt = 0;
    (void)mf_ai_memory_repo_status_counts(
        pool, user_id, ledger_id, &active_cnt, &candidate_cnt, &archived_cnt);

    csilk_json_t* counts = csilk_json_object();
    csilk_json_add_number(counts, "active", (double)active_cnt);
    csilk_json_add_number(counts, "candidate", (double)candidate_cnt);
    csilk_json_add_number(counts, "archived", (double)archived_cnt);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "total", (double)csilk_json_array_size(list));
    csilk_json_add_object(resp, "counts", counts);
    csilk_json_add_array(resp, "memories", list);
    *out_data = resp;
    set_err_out(out_code, out_msg, msg_sz, 0, "ok");
    return 0;
}

int
mf_memory_usecase_save(void*                       pool,
                       const mf_memory_save_cmd_t* cmd,
                       csilk_json_t**              out_data,
                       int*                        out_code,
                       char*                       out_msg,
                       size_t                      msg_sz)
{
    if (!pool || !cmd || cmd->user_id <= 0 || !out_data) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "参数错误");
        return -1;
    }
    ai_memory_sync_flush_completions(pool);

    if (!cmd->kind || !ai_user_memory_validate_kind(cmd->kind)) {
        set_err_out(
            out_code, out_msg, msg_sz, 1002, "kind 必须为 profile / preference / rule / fact");
        return -1;
    }
    int64_t eff_ledger_id = (cmd->ledger_id > 0) ? cmd->ledger_id : 0;
    if (eff_ledger_id > 0 && check_ledger_perm(pool, cmd->user_id, eff_ledger_id, true) != 0) {
        set_err_out(out_code, out_msg, msg_sz, 1004, "Forbidden: editor permission required");
        return -1;
    }
    if (!is_valid_date_prefix(cmd->expires_at)) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "expires_at 日期格式必须为 YYYY-MM-DD");
        return -1;
    }
    if (!is_valid_entity_type(cmd->linked_entity_type)) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "invalid linked_entity_type");
        return -1;
    }

    char clean_content[960];
    ai_user_memory_sanitize_text(
        cmd->content ? cmd->content : "", clean_content, sizeof(clean_content));
    if (!clean_content[0]) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "记忆内容不能为空");
        return -1;
    }
    char clean_title[200];
    ai_user_memory_sanitize_text(cmd->title ? cmd->title : "", clean_title, sizeof(clean_title));

    char norm_key[72];
    ai_user_memory_normalize_key(
        cmd->memory_key, clean_title[0] ? clean_title : clean_content, norm_key, sizeof(norm_key));

    bool          from_ai = (cmd->source && strcmp(cmd->source, "ai") == 0);
    csilk_json_t* existing =
        mf_ai_memory_repo_find_by_key(pool, cmd->user_id, eff_ledger_id, norm_key);
    bool          dedup_merged = false;
    csilk_json_t* similar_arr = NULL;

    if (from_ai && !existing) {
        mf_memory_vector_try_dedup(pool,
                                   cmd,
                                   clean_title,
                                   clean_content,
                                   norm_key,
                                   sizeof(norm_key),
                                   &existing,
                                   &dedup_merged,
                                   &similar_arr);
        if (!existing && (!similar_arr || csilk_json_array_size(similar_arr) == 0)) {
            mf_memory_lexical_try_dedup(pool,
                                        cmd,
                                        clean_title,
                                        clean_content,
                                        norm_key,
                                        sizeof(norm_key),
                                        &existing,
                                        &dedup_merged,
                                        &similar_arr);
        }
    }

    if (existing && from_ai) {
        if (db_get_int(existing, "locked") == 1) {
            csilk_json_free(existing);
            if (similar_arr) {
                csilk_json_free(similar_arr);
            }
            set_err_out(
                out_code, out_msg, msg_sz, 1004, "该记忆已被用户锁定，AI 无法静默覆盖");
            return -1;
        }
        if (db_get_int(existing, "enabled") == 0) {
            csilk_json_free(existing);
            if (similar_arr) {
                csilk_json_free(similar_arr);
            }
            set_err_out(
                out_code, out_msg, msg_sz, 1004, "该记忆已被用户停用，AI 无法自动重新启用");
            return -1;
        }
    }

    if (!existing) {
        int64_t cnt = mf_ai_memory_repo_count(pool, cmd->user_id);
        if (cnt < 0) {
            if (similar_arr) {
                csilk_json_free(similar_arr);
            }
            set_err_out(out_code, out_msg, msg_sz, 500, "统计长期记忆数量失败");
            return -1;
        }
        if (cnt >= MF_AI_MEMORY_MAX_PER_USER) {
            if (similar_arr) {
                csilk_json_free(similar_arr);
            }
            set_err_out(out_code,
                        out_msg,
                        msg_sz,
                        1004,
                        "用户长期记忆数量已达上限（100条），请先清理旧记忆");
            return -1;
        }
    }

    csilk_json_t* prev_snapshot = NULL;
    int           eff_pinned = 0;
    int           eff_enabled = 1;
    int           eff_locked = 0;
    if (existing) {
        prev_snapshot = build_memory_snapshot(existing);

        if (cmd->pinned >= 0) {
            eff_pinned = cmd->pinned ? 1 : 0;
        } else {
            eff_pinned = db_get_int(existing, "pinned") ? 1 : 0;
        }
        eff_enabled =
            (cmd->enabled >= 0) ? (cmd->enabled ? 1 : 0) : (db_get_int(existing, "enabled") ? 1 : 0);
        eff_locked =
            (cmd->locked >= 0) ? (cmd->locked ? 1 : 0) : (db_get_int(existing, "locked") ? 1 : 0);
    } else {
        eff_pinned = (cmd->pinned > 0) ? 1 : 0;
        eff_enabled = (cmd->enabled == 0) ? 0 : 1;
        eff_locked = (cmd->locked > 0) ? 1 : 0;
    }

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    db_tx_scope_t    scope;
    if (db_tx_scope_begin(db, "memory_usecase_save", &scope) != 0) {
        if (existing) {
            csilk_json_free(existing);
        }
        if (prev_snapshot) {
            csilk_json_free(prev_snapshot);
        }
        if (similar_arr) {
            csilk_json_free(similar_arr);
        }
        set_err_out(out_code, out_msg, msg_sz, 500, "开启事务失败");
        return -1;
    }

    int64_t mem_id = 0;
    int     urc = mf_ai_memory_repo_upsert_ex(pool,
                                          cmd->user_id,
                                          eff_ledger_id,
                                          cmd->kind,
                                          norm_key,
                                          clean_title,
                                          clean_content,
                                          from_ai ? "ai" : "user",
                                          eff_pinned,
                                          eff_enabled,
                                          "active",
                                          eff_locked,
                                          cmd->expires_at,
                                          cmd->source_session_id,
                                          &mem_id);
    if (urc != 0 || mem_id <= 0 ||
        (!existing && mf_ai_memory_repo_count(pool, cmd->user_id) > MF_AI_MEMORY_MAX_PER_USER)) {
        db_tx_scope_rollback(db, &scope);
        if (existing) {
            csilk_json_free(existing);
        }
        if (prev_snapshot) {
            csilk_json_free(prev_snapshot);
        }
        if (similar_arr) {
            csilk_json_free(similar_arr);
        }
        set_err_out(out_code, out_msg, msg_sz, urc == 0 && mem_id > 0 ? 1004 : 500, "保存记忆失败或超出上限");
        return -1;
    }

    bool update_link = (cmd->linked_entity_type != NULL);
    (void)mf_ai_memory_repo_update_link_stale(pool,
                                              cmd->user_id,
                                              mem_id,
                                              update_link,
                                              cmd->linked_entity_type,
                                              cmd->linked_entity_id,
                                              true,
                                              "");

    csilk_json_t* saved = mf_ai_memory_repo_get(pool, cmd->user_id, mem_id);
    if (saved) {
        enqueue_memory_sync_in_tx(pool, cmd->user_id, saved);
    }

    if (db_tx_scope_commit(db, &scope) != 0) {
        db_tx_scope_rollback(db, &scope);
        if (saved) {
            csilk_json_free(saved);
        }
        if (existing) {
            csilk_json_free(existing);
        }
        if (prev_snapshot) {
            csilk_json_free(prev_snapshot);
        }
        if (similar_arr) {
            csilk_json_free(similar_arr);
        }
        set_err_out(out_code, out_msg, msg_sz, 500, "提交记忆事务失败");
        return -1;
    }

    ai_memory_sync_kick(pool);

    csilk_json_t* res = saved ? saved : csilk_json_object();
    if (!saved) {
        csilk_json_add_number(res, "id", (double)mem_id);
        csilk_json_add_number(res, "ledger_id", (double)eff_ledger_id);
        csilk_json_add_string(res, "kind", cmd->kind);
        csilk_json_add_string(res, "memory_key", norm_key);
        csilk_json_add_string(res, "title", clean_title);
        csilk_json_add_string(res, "content", clean_content);
    }
    csilk_json_add_string(res, "action", existing ? "updated" : "created");
    if (dedup_merged) {
        csilk_json_add_bool(res, "dedup_merged", true);
    }
    if (prev_snapshot) {
        csilk_json_add_object(res, "previous", prev_snapshot);
    }
    if (similar_arr) {
        csilk_json_add_array(res, "similar_memories", similar_arr);
    }
    if (existing) {
        csilk_json_free(existing);
    }

    *out_data = res;
    set_err_out(out_code, out_msg, msg_sz, 0, "ok");
    return 0;
}

int
mf_memory_usecase_update(void*                         pool,
                         const mf_memory_update_cmd_t* cmd,
                         csilk_json_t**                out_data,
                         int*                          out_code,
                         char*                         out_msg,
                         size_t                        msg_sz)
{
    if (!pool || !cmd || cmd->user_id <= 0 || cmd->id <= 0 || !out_data) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "参数错误");
        return -1;
    }
    ai_memory_sync_flush_completions(pool);

    if (cmd->kind && cmd->kind[0] && !ai_user_memory_validate_kind(cmd->kind)) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "invalid kind");
        return -1;
    }
    if (cmd->status && cmd->status[0] && !is_valid_status_val(cmd->status)) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "invalid status");
        return -1;
    }
    if (!cmd->clear_expires_at && cmd->expires_at && !is_valid_date_prefix(cmd->expires_at)) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "expires_at 日期格式必须为 YYYY-MM-DD");
        return -1;
    }
    if (!cmd->clear_link && cmd->linked_entity_type && !is_valid_entity_type(cmd->linked_entity_type)) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "invalid linked_entity_type");
        return -1;
    }
    if (cmd->ledger_id > 0 && check_ledger_perm(pool, cmd->user_id, cmd->ledger_id, true) != 0) {
        set_err_out(out_code, out_msg, msg_sz, 1004, "Forbidden: editor permission required");
        return -1;
    }

    char        clean_title[200];
    const char* title_arg = NULL;
    if (cmd->title) {
        ai_user_memory_sanitize_text(cmd->title, clean_title, sizeof(clean_title));
        title_arg = clean_title;
    }
    char        clean_content[960];
    const char* content_arg = NULL;
    if (cmd->content) {
        ai_user_memory_sanitize_text(cmd->content, clean_content, sizeof(clean_content));
        if (!clean_content[0]) {
            set_err_out(out_code, out_msg, msg_sz, 1002, "content 不能为空");
            return -1;
        }
        content_arg = clean_content;
    }

    csilk_json_t* cur = mf_ai_memory_repo_get(pool, cmd->user_id, cmd->id);
    if (!cur) {
        set_err_out(out_code, out_msg, msg_sz, 1003, "记忆条目不存在或无权限");
        return -1;
    }
    if (cmd->ledger_id >= 0 && cmd->ledger_id != db_get_int(cur, "ledger_id")) {
        const char*   mk = csilk_json_get_string(cur, "memory_key");
        csilk_json_t* dup = mf_ai_memory_repo_find_by_key(pool, cmd->user_id, cmd->ledger_id, mk);
        if (dup) {
            csilk_json_free(dup);
            csilk_json_free(cur);
            set_err_out(
                out_code, out_msg, msg_sz, 1004, "目标作用域已存在相同 memory_key 的记忆");
            return -1;
        }
    }
    csilk_json_free(cur);

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    db_tx_scope_t    scope;
    if (db_tx_scope_begin(db, "memory_usecase_update", &scope) != 0) {
        set_err_out(out_code, out_msg, msg_sz, 500, "开启事务失败");
        return -1;
    }

    if (mf_ai_memory_repo_update_ex(pool,
                                    cmd->user_id,
                                    cmd->id,
                                    cmd->ledger_id,
                                    cmd->kind,
                                    title_arg,
                                    content_arg,
                                    cmd->pinned,
                                    cmd->enabled,
                                    cmd->locked,
                                    cmd->status,
                                    cmd->expires_at,
                                    cmd->clear_expires_at) != 0) {
        db_tx_scope_rollback(db, &scope);
        set_err_out(out_code, out_msg, msg_sz, 1003, "更新记忆失败");
        return -1;
    }

    if (cmd->status && strcmp(cmd->status, "active") == 0 &&
        mf_ai_memory_repo_clear_archive_meta(pool, cmd->user_id, cmd->id) != 0) {
        db_tx_scope_rollback(db, &scope);
        set_err_out(out_code, out_msg, msg_sz, 500, "清理归档标记失败");
        return -1;
    }

    bool update_link = cmd->clear_link || (cmd->linked_entity_type != NULL);
    bool clear_stale = (content_arg != NULL) || update_link;
    if (update_link || clear_stale) {
        const char* lt = cmd->clear_link ? "" : cmd->linked_entity_type;
        int64_t     lid = cmd->clear_link ? 0 : cmd->linked_entity_id;
        (void)mf_ai_memory_repo_update_link_stale(
            pool, cmd->user_id, cmd->id, update_link, lt, lid, clear_stale, "");
    }

    csilk_json_t* updated = mf_ai_memory_repo_get(pool, cmd->user_id, cmd->id);
    if (updated) {
        enqueue_memory_sync_in_tx(pool, cmd->user_id, updated);
    }

    if (db_tx_scope_commit(db, &scope) != 0) {
        db_tx_scope_rollback(db, &scope);
        if (updated) {
            csilk_json_free(updated);
        }
        set_err_out(out_code, out_msg, msg_sz, 500, "提交更新事务失败");
        return -1;
    }

    ai_memory_sync_kick(pool);
    *out_data = updated ? updated : csilk_json_object();
    set_err_out(out_code, out_msg, msg_sz, 0, "ok");
    return 0;
}

int
mf_memory_usecase_delete_ex(void*          pool,
                            int64_t        user_id,
                            int64_t        id,
                            bool           from_ai,
                            csilk_json_t** out_previous,
                            int*           out_code,
                            char*          out_msg,
                            size_t         msg_sz)
{
    if (out_previous) {
        *out_previous = NULL;
    }
    if (!pool || user_id <= 0 || id <= 0) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "无效的记忆 ID");
        return -1;
    }
    ai_memory_sync_flush_completions(pool);

    csilk_json_t* existing = mf_ai_memory_repo_get(pool, user_id, id);
    if (!existing) {
        set_err_out(out_code, out_msg, msg_sz, 1003, "记忆条目不存在或无权限");
        return -1;
    }
    if (from_ai && db_get_int(existing, "locked") == 1) {
        csilk_json_free(existing);
        set_err_out(out_code, out_msg, msg_sz, 1004, "该记忆已被用户锁定，AI 无法删除");
        return -1;
    }
    csilk_json_t* prev_snap = out_previous ? build_memory_snapshot(existing) : NULL;
    csilk_json_free(existing);

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    db_tx_scope_t    scope;
    if (db_tx_scope_begin(db, "memory_usecase_delete", &scope) != 0) {
        if (prev_snap) {
            csilk_json_free(prev_snap);
        }
        set_err_out(out_code, out_msg, msg_sz, 500, "开启事务失败");
        return -1;
    }
    if (mf_ai_memory_repo_delete(pool, user_id, id) != 0) {
        db_tx_scope_rollback(db, &scope);
        if (prev_snap) {
            csilk_json_free(prev_snap);
        }
        set_err_out(out_code, out_msg, msg_sz, 1003, "记忆条目不存在或无权限");
        return -1;
    }
    (void)mf_ai_memory_outbox_enqueue(pool, user_id, id, "delete", "{}");
    if (db_tx_scope_commit(db, &scope) != 0) {
        db_tx_scope_rollback(db, &scope);
        if (prev_snap) {
            csilk_json_free(prev_snap);
        }
        set_err_out(out_code, out_msg, msg_sz, 500, "提交删除事务失败");
        return -1;
    }
    ai_memory_sync_kick(pool);
    if (out_previous) {
        *out_previous = prev_snap;
    }
    set_err_out(out_code, out_msg, msg_sz, 0, "ok");
    return 0;
}

int
mf_memory_usecase_delete(
    void* pool, int64_t user_id, int64_t id, int* out_code, char* out_msg, size_t msg_sz)
{
    return mf_memory_usecase_delete_ex(
        pool, user_id, id, false, NULL, out_code, out_msg, msg_sz);
}

int
mf_memory_usecase_delete_by_key_ex(void*          pool,
                                   int64_t        user_id,
                                   int64_t        ledger_id,
                                   const char*    memory_key,
                                   bool           from_ai,
                                   int64_t*       out_deleted_id,
                                   csilk_json_t** out_previous,
                                   int*           out_code,
                                   char*          out_msg,
                                   size_t         msg_sz)
{
    if (out_previous) {
        *out_previous = NULL;
    }
    if (!pool || user_id <= 0 || !memory_key || !memory_key[0]) {
        set_err_out(out_code, out_msg, msg_sz, 1002, "请提供有效的 memory_key");
        return -1;
    }
    if (ledger_id > 0 && check_ledger_perm(pool, user_id, ledger_id, true) != 0) {
        set_err_out(out_code, out_msg, msg_sz, 1004, "Forbidden: editor permission required");
        return -1;
    }
    ai_memory_sync_flush_completions(pool);

    char norm_key[72];
    ai_user_memory_normalize_key(memory_key, NULL, norm_key, sizeof(norm_key));

    int64_t       target_lid = (ledger_id > 0) ? ledger_id : 0;
    csilk_json_t* existing =
        mf_ai_memory_repo_find_by_key(pool, user_id, target_lid, norm_key);
    if (!existing && target_lid > 0) {
        target_lid = 0;
        existing = mf_ai_memory_repo_find_by_key(pool, user_id, 0, norm_key);
    }
    if (!existing) {
        set_err_out(out_code, out_msg, msg_sz, 1003, "未找到对应的 memory_key");
        return -1;
    }
    if (from_ai && db_get_int(existing, "locked") == 1) {
        csilk_json_free(existing);
        set_err_out(out_code, out_msg, msg_sz, 1004, "该记忆已被用户锁定，AI 无法删除");
        return -1;
    }
    int64_t       did = db_get_int(existing, "id");
    csilk_json_t* prev_snap = out_previous ? build_memory_snapshot(existing) : NULL;
    csilk_json_free(existing);

    csilk_db_pool_t* db = (csilk_db_pool_t*)pool;
    db_tx_scope_t    scope;
    if (db_tx_scope_begin(db, "memory_usecase_del_key", &scope) != 0) {
        if (prev_snap) {
            csilk_json_free(prev_snap);
        }
        set_err_out(out_code, out_msg, msg_sz, 500, "开启事务失败");
        return -1;
    }
    if (mf_ai_memory_repo_delete(pool, user_id, did) != 0) {
        db_tx_scope_rollback(db, &scope);
        if (prev_snap) {
            csilk_json_free(prev_snap);
        }
        set_err_out(out_code, out_msg, msg_sz, 1003, "未找到对应的 memory_key");
        return -1;
    }
    (void)mf_ai_memory_outbox_enqueue(pool, user_id, did, "delete", "{}");
    if (db_tx_scope_commit(db, &scope) != 0) {
        db_tx_scope_rollback(db, &scope);
        if (prev_snap) {
            csilk_json_free(prev_snap);
        }
        set_err_out(out_code, out_msg, msg_sz, 500, "提交删除事务失败");
        return -1;
    }
    if (out_deleted_id) {
        *out_deleted_id = did;
    }
    if (out_previous) {
        *out_previous = prev_snap;
    }
    ai_memory_sync_kick(pool);
    set_err_out(out_code, out_msg, msg_sz, 0, "ok");
    return 0;
}

int
mf_memory_usecase_delete_by_key(void*       pool,
                                int64_t     user_id,
                                int64_t     ledger_id,
                                const char* memory_key,
                                int64_t*    out_deleted_id,
                                int*        out_code,
                                char*       out_msg,
                                size_t      msg_sz)
{
    return mf_memory_usecase_delete_by_key_ex(pool,
                                              user_id,
                                              ledger_id,
                                              memory_key,
                                              false,
                                              out_deleted_id,
                                              NULL,
                                              out_code,
                                              out_msg,
                                              msg_sz);
}
