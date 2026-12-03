#include "interfaces/http/controllers/ai_memory_controller.h"
#include "application/ai/memory_usecases.h"
#include "application/auth/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "common/response.h"
#include "domain/category/repository.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "services/ai/memory/user_memory.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int64_t
parse_id_strict(const char* s)
{
    if (!s || !s[0]) {
        return -1;
    }
    char*   end = NULL;
    int64_t val = strtoll(s, &end, 10);
    if (!end || *end != '\0' || val <= 0) {
        return -1;
    }
    return val;
}

static void
respond_usecase_err(csilk_ctx_t* c, int code, const char* msg)
{
    if (code == 1002) {
        respond_bad_request(c, msg);
    } else if (code == 1001) {
        respond_unauthorized(c);
    } else {
        respond_error(c, code > 0 ? code : 500, msg);
    }
}

static void
api_ai_memories_list_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* q_lid = csilk_get_query(c, "ledger_id");
    int64_t     ledger_id = 0;
    if (q_lid && q_lid[0]) {
        ledger_id = parse_id_strict(q_lid);
        if (ledger_id <= 0) {
            ledger_id = 0;
        }
    }

    const char* kind = csilk_get_query(c, "kind");
    const char* status = csilk_get_query(c, "status");
    const char* source = csilk_get_query(c, "source");
    const char* inc_dis_str = csilk_get_query(c, "include_disabled");
    bool        include_disabled = !inc_dis_str || strcmp(inc_dis_str, "0") != 0;
    const char* inc_exp_str = csilk_get_query(c, "include_expired");
    bool        include_expired = !inc_exp_str || strcmp(inc_exp_str, "0") != 0;

    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_list(db_get_pool(),
                               user_id,
                               ledger_id,
                               kind,
                               status,
                               source,
                               include_disabled,
                               include_expired,
                               &resp,
                               &code,
                               msg,
                               sizeof(msg)) != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_create_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    mf_memory_save_cmd_t cmd = {0};
    cmd.user_id = user_id;
    cmd.ledger_id = db_get_int(body, "ledger_id");
    cmd.kind = csilk_json_get_string(body, "kind");
    cmd.memory_key = csilk_json_get_string(body, "memory_key");
    cmd.title = csilk_json_get_string(body, "title");
    cmd.content = csilk_json_get_string(body, "content");
    cmd.source = "user";
    cmd.pinned = csilk_json_get(body, "pinned")
                     ? (csilk_json_get_bool(body, "pinned") || db_get_int(body, "pinned") ? 1 : 0)
                     : 0;
    cmd.enabled =
        csilk_json_get(body, "enabled")
            ? (csilk_json_get_bool(body, "enabled") || db_get_int(body, "enabled") ? 1 : 0)
            : 1;
    cmd.locked = csilk_json_get(body, "locked")
                     ? (csilk_json_get_bool(body, "locked") || db_get_int(body, "locked") ? 1 : 0)
                     : 0;
    cmd.expires_at = csilk_json_get_string(body, "expires_at");
    cmd.linked_entity_type = csilk_json_get_string(body, "linked_entity_type");
    cmd.linked_entity_id = db_get_int(body, "linked_entity_id");

    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    int           rc =
        mf_memory_usecase_save(db_get_pool(), &cmd, &resp, &code, msg, sizeof(msg));
    csilk_json_free(body);
    if (rc != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_update_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t mem_id = parse_id_strict(csilk_get_param(c, "id"));
    if (mem_id <= 0) {
        respond_bad_request(c, "无效的记忆 ID");
        return;
    }

    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    mf_memory_update_cmd_t cmd = {0};
    cmd.user_id = user_id;
    cmd.id = mem_id;
    cmd.ledger_id = csilk_json_get(body, "ledger_id") ? db_get_int(body, "ledger_id") : -1;
    cmd.kind = csilk_json_get_string(body, "kind");
    cmd.title = csilk_json_get(body, "title")
                    ? (csilk_json_get_string(body, "title") ? csilk_json_get_string(body, "title") : "")
                    : NULL;
    cmd.content = csilk_json_get(body, "content")
                      ? (csilk_json_get_string(body, "content")
                             ? csilk_json_get_string(body, "content")
                             : "")
                      : NULL;
    cmd.pinned =
        csilk_json_get(body, "pinned")
            ? (csilk_json_get_bool(body, "pinned") || db_get_int(body, "pinned") ? 1 : 0)
            : -1;
    cmd.enabled =
        csilk_json_get(body, "enabled")
            ? (csilk_json_get_bool(body, "enabled") || db_get_int(body, "enabled") ? 1 : 0)
            : -1;
    cmd.locked =
        csilk_json_get(body, "locked")
            ? (csilk_json_get_bool(body, "locked") || db_get_int(body, "locked") ? 1 : 0)
            : -1;
    cmd.status = csilk_json_get_string(body, "status");

    const csilk_json_t* exp_node = csilk_json_get(body, "expires_at");
    if (exp_node) {
        if (csilk_json_is_null(exp_node)) {
            cmd.clear_expires_at = true;
        } else {
            const char* es = csilk_json_get_string(body, "expires_at");
            if (!es || !es[0]) {
                cmd.clear_expires_at = true;
            } else {
                cmd.expires_at = es;
            }
        }
    }
    const csilk_json_t* link_type_node = csilk_json_get(body, "linked_entity_type");
    if (link_type_node) {
        const char* lt = csilk_json_is_null(link_type_node)
                             ? NULL
                             : csilk_json_get_string(body, "linked_entity_type");
        int64_t     lid = db_get_int(body, "linked_entity_id");
        if (!lt || !lt[0] || lid <= 0) {
            cmd.clear_link = true;
        } else {
            cmd.linked_entity_type = lt;
            cmd.linked_entity_id = lid;
        }
    }

    csilk_json_t* updated = NULL;
    int           code = 0;
    char          msg[256] = {0};
    int           rc =
        mf_memory_usecase_update(db_get_pool(), &cmd, &updated, &code, msg, sizeof(msg));
    csilk_json_free(body);
    if (rc != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, updated);
}

static void
api_ai_memories_delete_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t mem_id = parse_id_strict(csilk_get_param(c, "id"));
    if (mem_id <= 0) {
        respond_bad_request(c, "无效的记忆 ID");
        return;
    }
    int  code = 0;
    char msg[256] = {0};
    if (mf_memory_usecase_delete(db_get_pool(), user_id, mem_id, &code, msg, sizeof(msg)) != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "deleted", (double)mem_id);
    respond_ok(c, resp);
}

static void
api_ai_memories_vector_status_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_vector_status(db_get_pool(), user_id, &resp, &code, msg, sizeof(msg)) !=
        0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_vector_reindex_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_vector_reindex(db_get_pool(), user_id, &resp, &code, msg, sizeof(msg)) !=
        0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_vector_test_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    if (!auth_usecase_is_instance_admin(db_get_pool(), user_id)) {
        respond_error(c, 1004, "仅实例管理员可测试向量服务配置");
        return;
    }
    csilk_json_t* body = csilk_bind_json(c);
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    int           rc = mf_memory_usecase_vector_test(body, &resp, &code, msg, sizeof(msg));
    if (body) {
        csilk_json_free(body);
    }
    if (rc != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_vector_retry_failed_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_vector_retry_failed(db_get_pool(), user_id, &resp, &code, msg, sizeof(msg)) !=
        0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_vector_reset_collection_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    if (!auth_usecase_is_instance_admin(db_get_pool(), user_id)) {
        respond_error(c, 1004, "仅实例管理员可重建向量集合");
        return;
    }
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_vector_reset_collection(db_get_pool(), &resp, &code, msg, sizeof(msg)) !=
        0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_budgets_list_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "viewer");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* list = mf_budget_repo_list(db_get_pool(), user_id, ledger_id);
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "ledger_id", (double)ledger_id);
    csilk_json_add_array(resp, "budgets", list ? list : csilk_json_array());
    respond_ok(c, resp);
}

static void
api_budgets_upsert_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t ledger_id = ctx_ledger_id(c, user_id, "editor");
    if (ledger_id < 0) {
        return;
    }

    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }

    int64_t body_lid = db_get_int(body, "ledger_id");
    if (body_lid > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(db_get_pool(), body_lid, user_id, role, sizeof(role)) ||
            (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
            csilk_json_free(body);
            respond_error(c, 1004, "Forbidden: editor permission required");
            return;
        }
        ledger_id = body_lid;
    }

    int64_t     category_id = db_get_int(body, "category_id");
    double      monthly_limit = db_get_num(body, "monthly_limit");
    double      threshold = csilk_json_get(body, "alert_threshold_pct")
                                ? db_get_num(body, "alert_threshold_pct")
                                : 80.0;
    const char* note = csilk_json_get_string(body, "note");

    if (category_id < 0) {
        csilk_json_free(body);
        respond_bad_request(c, "category_id 不能为负数");
        return;
    }
    if (!isfinite(monthly_limit) || monthly_limit <= 0.0) {
        csilk_json_free(body);
        respond_bad_request(c, "monthly_limit 必须大于 0");
        return;
    }
    if (category_id > 0 &&
        mf_category_repo_exists(db_get_pool(), user_id, ledger_id, category_id) <= 0) {
        csilk_json_free(body);
        respond_error(c, 1003, "指定分类不存在");
        return;
    }

    char clean_note[256];
    ai_user_memory_sanitize_text(note ? note : "", clean_note, sizeof(clean_note));
    csilk_json_free(body);

    int64_t out_id = 0;
    if (mf_budget_repo_upsert(db_get_pool(),
                              user_id,
                              ledger_id,
                              category_id,
                              monthly_limit,
                              threshold,
                              clean_note,
                              &out_id) != 0 ||
        out_id <= 0) {
        respond_error(c, 500, "保存预算失败");
        return;
    }

    csilk_json_t* saved = mf_budget_repo_get_by_id(db_get_pool(), user_id, out_id);
    respond_ok(c, saved ? saved : csilk_json_object());
}

static void
api_budgets_delete_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t budget_id = parse_id_strict(csilk_get_param(c, "id"));
    if (budget_id <= 0) {
        respond_bad_request(c, "无效的预算 ID");
        return;
    }

    csilk_json_t* cur = mf_budget_repo_get_by_id(db_get_pool(), user_id, budget_id);
    if (!cur) {
        respond_error(c, 1003, "预算条目不存在或无权限");
        return;
    }
    int64_t b_lid = db_get_int(cur, "ledger_id");
    csilk_json_free(cur);

    if (b_lid > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(db_get_pool(), b_lid, user_id, role, sizeof(role)) ||
            (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
            respond_error(c, 1004, "Forbidden: editor permission required");
            return;
        }
    }

    if (mf_budget_repo_delete_by_id(db_get_pool(), user_id, budget_id) != 0) {
        respond_error(c, 1003, "预算条目不存在或无权限");
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "deleted", (double)budget_id);
    respond_ok(c, resp);
}

static void
handle_memory_id_transition(csilk_ctx_t* c, bool is_approve)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t mem_id = parse_id_strict(csilk_get_param(c, "id"));
    if (mem_id <= 0) {
        respond_bad_request(c, "无效的记忆 ID");
        return;
    }
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    int           rc = is_approve
                           ? mf_memory_usecase_approve(
                                 db_get_pool(), user_id, mem_id, &resp, &code, msg, sizeof(msg))
                           : mf_memory_usecase_restore(
                                 db_get_pool(), user_id, mem_id, &resp, &code, msg, sizeof(msg));
    if (rc != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_approve_handler(csilk_ctx_t* c)
{
    handle_memory_id_transition(c, true);
}

static void
api_ai_memories_restore_handler(csilk_ctx_t* c)
{
    handle_memory_id_transition(c, false);
}

static void
api_ai_memories_batch_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }
    const csilk_json_t* ids = csilk_json_get(body, "ids");
    const char*         action = csilk_json_get_string(body, "action");
    csilk_json_t*       resp = NULL;
    int                 code = 0;
    char                msg[256] = {0};
    int rc = mf_memory_usecase_batch(db_get_pool(), user_id, ids, action, &resp, &code, msg, sizeof(msg));
    csilk_json_free(body);
    if (rc != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_export_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    const char*   fmt = csilk_get_query(c, "format");
    csilk_json_t* json_doc = NULL;
    char*         md_str = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_export(
            db_get_pool(), user_id, fmt, &json_doc, &md_str, &code, msg, sizeof(msg)) != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    if (md_str) {
        csilk_status(c, CSILK_STATUS_OK);
        csilk_set_header(c, "Content-Type", "text/markdown; charset=utf-8");
        csilk_set_header(
            c, "Content-Disposition", "attachment; filename=\"minefolio-memories.md\"");
        (void)csilk_response_write(c, md_str, strlen(md_str));
        csilk_response_end(c);
        free(md_str);
        return;
    }
    respond_ok(c, json_doc);
}

static void
api_ai_memories_import_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }
    const csilk_json_t* arr = csilk_json_is_array(body) ? body : csilk_json_get(body, "memories");
    const char*         mode =
        csilk_json_is_object(body) ? csilk_json_get_string(body, "conflict_mode") : NULL;
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    int rc = mf_memory_usecase_import(db_get_pool(), user_id, arr, mode, &resp, &code, msg, sizeof(msg));
    csilk_json_free(body);
    if (rc != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_distill_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_json_t* body = csilk_bind_json(c);
    if (!body) {
        respond_bad_request(c, "请求体必须为 JSON");
        return;
    }
    int64_t       sid = db_get_int(body, "session_id");
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    int rc = mf_memory_usecase_distill_session(db_get_pool(), user_id, sid, &resp, &code, msg, sizeof(msg));
    csilk_json_free(body);
    if (rc != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

static void
api_ai_memories_check_stale_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_json_t* resp = NULL;
    int           code = 0;
    char          msg[256] = {0};
    if (mf_memory_usecase_check_stale(db_get_pool(), user_id, &resp, &code, msg, sizeof(msg)) != 0) {
        respond_usecase_err(c, code, msg);
        return;
    }
    respond_ok(c, resp);
}

void
register_ai_memory_routes(csilk_app_t* app)
{
    csilk_app_get_ext(app,
                      "/api/ai/memories",
                      api_ai_memories_list_handler,
                      NULL,
                      NULL,
                      "List AI user memories",
                      "Returns persisted user financial memories (global + ledger)");
    csilk_app_post_ext(app,
                       "/api/ai/memories",
                       api_ai_memories_create_handler,
                       NULL,
                       NULL,
                       "Create or upsert AI user memory",
                       "Creates or idempotently updates a long-term financial memory");
    csilk_app_post_ext(app,
                       "/api/ai/memories/batch",
                       api_ai_memories_batch_handler,
                       NULL,
                       NULL,
                       "Batch update AI user memories",
                       "Applies approve/restore/archive/delete/enable/disable/lock/unlock to IDs");
    csilk_app_get_ext(app,
                      "/api/ai/memories/export",
                      api_ai_memories_export_handler,
                      NULL,
                      NULL,
                      "Export AI user memories",
                      "Exports user memories as JSON or Markdown");
    csilk_app_post_ext(app,
                       "/api/ai/memories/import",
                       api_ai_memories_import_handler,
                       NULL,
                       NULL,
                       "Import AI user memories",
                       "Imports user memories with skip/overwrite conflict handling");
    csilk_app_post_ext(app,
                       "/api/ai/memories/distill",
                       api_ai_memories_distill_handler,
                       NULL,
                       NULL,
                       "Distill session candidate memories",
                       "Enqueues background candidate memory distillation for a chat session");
    csilk_app_post_ext(app,
                       "/api/ai/memories/check-stale",
                       api_ai_memories_check_stale_handler,
                       NULL,
                       NULL,
                       "Check stale and cold memories",
                       "Verifies linked entities and identifies unhit old fact memories");
    csilk_app_get_ext(app,
                      "/api/ai/memories/vector/status",
                      api_ai_memories_vector_status_handler,
                      NULL,
                      NULL,
                      "Get AI memory vector sync status",
                      "Returns Qdrant & embedding configuration and indexing progress");
    csilk_app_post_ext(app,
                       "/api/ai/memories/vector/reindex",
                       api_ai_memories_vector_reindex_handler,
                       NULL,
                       NULL,
                       "Reindex AI user memories",
                       "Queues all active memories for vector embedding & Qdrant sync");
    csilk_app_post_ext(app,
                       "/api/ai/memories/vector/test",
                       api_ai_memories_vector_test_handler,
                       NULL,
                       NULL,
                       "Test AI vector & embedding connectivity",
                       "Probes Qdrant health and embedding endpoint");
    csilk_app_post_ext(app,
                       "/api/ai/memories/vector/retry-failed",
                       api_ai_memories_vector_retry_failed_handler,
                       NULL,
                       NULL,
                       "Retry failed vector sync outbox items",
                       "Resets attempts on failed outbox items and kicks sync");
    csilk_app_post_ext(app,
                       "/api/ai/memories/vector/reset-collection",
                       api_ai_memories_vector_reset_collection_handler,
                       NULL,
                       NULL,
                       "Reset Qdrant vector collection",
                       "Admin-only: deletes collection, clears embedded metadata, and reindexes");
    csilk_app_post_ext(app,
                       "/api/ai/memories/:id/approve",
                       api_ai_memories_approve_handler,
                       NULL,
                       NULL,
                       "Approve candidate AI memory",
                       "Promotes a candidate memory to active status");
    csilk_app_post_ext(app,
                       "/api/ai/memories/:id/restore",
                       api_ai_memories_restore_handler,
                       NULL,
                       NULL,
                       "Restore archived AI memory",
                       "Restores an archived memory to active status");
    csilk_app_put_ext(app,
                      "/api/ai/memories/:id",
                      api_ai_memories_update_handler,
                      NULL,
                      NULL,
                      "Update AI user memory",
                      "Updates a saved memory entry");
    csilk_app_delete_ext(app,
                         "/api/ai/memories/:id",
                         api_ai_memories_delete_handler,
                         NULL,
                         NULL,
                         "Delete AI user memory",
                         "Deletes a saved memory entry");

    csilk_app_get_ext(app,
                      "/api/budgets",
                      api_budgets_list_handler,
                      NULL,
                      NULL,
                      "List monthly budgets",
                      "Returns persisted monthly total and category budget limits");
    csilk_app_put_ext(app,
                      "/api/budgets",
                      api_budgets_upsert_handler,
                      NULL,
                      NULL,
                      "Upsert monthly budget",
                      "Creates or updates total or category monthly budget limit");
    csilk_app_delete_ext(app,
                         "/api/budgets/:id",
                         api_budgets_delete_handler,
                         NULL,
                         NULL,
                         "Delete monthly budget",
                         "Deletes a budget limit entry");
}
