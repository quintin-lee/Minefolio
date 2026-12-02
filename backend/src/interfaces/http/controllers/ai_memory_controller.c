#include "interfaces/http/controllers/ai_memory_controller.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "common/response.h"
#include "domain/category/repository.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "services/ai/memory/user_memory.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define AI_MEMORY_MAX_PER_USER 100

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
        if (ledger_id > 0) {
            char role[32] = {0};
            if (!ledger_get_user_role(db_get_pool(), ledger_id, user_id, role, sizeof(role))) {
                respond_error(c, 1004, "Forbidden: no access to ledger");
                return;
            }
        }
    }

    const char* kind = csilk_get_query(c, "kind");
    if (kind && kind[0] && !ai_user_memory_validate_kind(kind)) {
        respond_bad_request(c, "invalid kind parameter");
        return;
    }
    const char* inc_dis_str = csilk_get_query(c, "include_disabled");
    bool        include_disabled =
        !inc_dis_str || strcmp(inc_dis_str, "0") != 0; /* 管理接口默认含禁用项 */

    csilk_json_t* list =
        mf_ai_memory_repo_list(db_get_pool(), user_id, ledger_id, include_disabled, kind);
    if (!list) {
        respond_error(c, 500, "查询长期记忆失败");
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "total", (double)csilk_json_array_size(list));
    csilk_json_add_array(resp, "memories", list);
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

    const char* raw_kind = csilk_json_get_string(body, "kind");
    const char* raw_content = csilk_json_get_string(body, "content");
    const char* raw_title = csilk_json_get_string(body, "title");
    const char* raw_key = csilk_json_get_string(body, "memory_key");
    int64_t     ledger_id = db_get_int(body, "ledger_id");
    int         pinned = csilk_json_get_bool(body, "pinned") ? 1 : (db_get_int(body, "pinned") ? 1 : 0);
    int         enabled = csilk_json_get(body, "enabled")
                              ? (csilk_json_get_bool(body, "enabled") || db_get_int(body, "enabled") ? 1 : 0)
                              : 1;

    if (!raw_kind || !ai_user_memory_validate_kind(raw_kind)) {
        csilk_json_free(body);
        respond_bad_request(c, "kind 必须为 profile / preference / rule / fact");
        return;
    }
    char kind[32] = {0};
    snprintf(kind, sizeof(kind), "%s", raw_kind);
    if (ledger_id > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(db_get_pool(), ledger_id, user_id, role, sizeof(role)) ||
            (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
            csilk_json_free(body);
            respond_error(c, 1004, "Forbidden: editor permission required");
            return;
        }
    } else {
        ledger_id = 0;
    }

    char clean_content[512];
    ai_user_memory_sanitize_text(raw_content ? raw_content : "", clean_content, sizeof(clean_content));
    if (!clean_content[0]) {
        csilk_json_free(body);
        respond_bad_request(c, "记忆内容不能为空");
        return;
    }

    char clean_title[128];
    ai_user_memory_sanitize_text(raw_title ? raw_title : "", clean_title, sizeof(clean_title));

    char norm_key[72];
    ai_user_memory_normalize_key(
        raw_key, clean_title[0] ? clean_title : clean_content, norm_key, sizeof(norm_key));

    csilk_json_free(body);

    /* 若为全新键，校验单用户上限 */
    csilk_json_t* cur_list =
        mf_ai_memory_repo_list(db_get_pool(), user_id, ledger_id, true, NULL);
    if (!cur_list) {
        respond_error(c, 500, "查询长期记忆失败");
        return;
    }
    bool key_exists = false;
    if (csilk_json_is_array(cur_list)) {
        size_t n = csilk_json_array_size(cur_list);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* r = csilk_json_array_get(cur_list, i);
            const char*         ek = csilk_json_get_string(r, "memory_key");
            int64_t             elid = db_get_int(r, "ledger_id");
            if (elid == ledger_id && ek && strcmp(ek, norm_key) == 0) {
                key_exists = true;
                break;
            }
        }
    }
    csilk_json_free(cur_list);

    int64_t mem_cnt = mf_ai_memory_repo_count(db_get_pool(), user_id);
    if (mem_cnt < 0) {
        respond_error(c, 500, "统计长期记忆数量失败");
        return;
    }
    if (!key_exists && mem_cnt >= AI_MEMORY_MAX_PER_USER) {
        respond_error(c, 1004, "长期记忆条目数量已达上限（100条）");
        return;
    }

    int64_t out_id = 0;
    if (mf_ai_memory_repo_upsert(db_get_pool(),
                                 user_id,
                                 ledger_id,
                                 kind,
                                 norm_key,
                                 clean_title,
                                 clean_content,
                                 "user",
                                 pinned,
                                 enabled,
                                 &out_id) != 0 ||
        out_id <= 0) {
        respond_error(c, 500, "保存记忆失败");
        return;
    }

    csilk_json_t* item = mf_ai_memory_repo_get(db_get_pool(), user_id, out_id);
    if (item) {
        respond_ok(c, item);
    } else {
        csilk_json_t* fallback = csilk_json_object();
        csilk_json_add_number(fallback, "id", (double)out_id);
        respond_ok(c, fallback);
    }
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

    const char* kind = csilk_json_get_string(body, "kind");
    if (kind && kind[0] && !ai_user_memory_validate_kind(kind)) {
        csilk_json_free(body);
        respond_bad_request(c, "invalid kind");
        return;
    }

    char        clean_title[128];
    const char* title_arg = NULL;
    if (csilk_json_get(body, "title")) {
        const char* rt = csilk_json_get_string(body, "title");
        ai_user_memory_sanitize_text(rt ? rt : "", clean_title, sizeof(clean_title));
        title_arg = clean_title;
    }

    char        clean_content[512];
    const char* content_arg = NULL;
    if (csilk_json_get(body, "content")) {
        const char* rc = csilk_json_get_string(body, "content");
        ai_user_memory_sanitize_text(rc ? rc : "", clean_content, sizeof(clean_content));
        if (!clean_content[0]) {
            csilk_json_free(body);
            respond_bad_request(c, "content 不能为空");
            return;
        }
        content_arg = clean_content;
    }

    int pinned = -1;
    if (csilk_json_get(body, "pinned")) {
        pinned = (csilk_json_get_bool(body, "pinned") || db_get_int(body, "pinned")) ? 1 : 0;
    }
    int enabled = -1;
    if (csilk_json_get(body, "enabled")) {
        enabled = (csilk_json_get_bool(body, "enabled") || db_get_int(body, "enabled")) ? 1 : 0;
    }

    int rc = mf_ai_memory_repo_update(
        db_get_pool(), user_id, mem_id, kind, title_arg, content_arg, pinned, enabled);
    csilk_json_free(body);

    if (rc != 0) {
        respond_error(c, 1003, "记忆条目不存在或无权限");
        return;
    }

    csilk_json_t* updated = mf_ai_memory_repo_get(db_get_pool(), user_id, mem_id);
    if (!updated) {
        respond_error(c, 500, "读取更新后的记忆失败");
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
    if (mf_ai_memory_repo_delete(db_get_pool(), user_id, mem_id) != 0) {
        respond_error(c, 1003, "记忆条目不存在或无权限");
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "deleted", (double)mem_id);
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

    int64_t category_id = db_get_int(body, "category_id");
    double  monthly_limit = db_get_num(body, "monthly_limit");
    double  threshold = csilk_json_get(body, "alert_threshold_pct")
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
