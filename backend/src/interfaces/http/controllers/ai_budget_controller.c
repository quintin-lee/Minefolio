#include "interfaces/http/controllers/ai_memory_controller_internal.h"
#include "common/ledger_utils.h"
#include "domain/category/repository.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "services/ai/memory/user_memory.h"
#include <math.h>
#include <string.h>

void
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

void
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

void
api_budgets_delete_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t budget_id = mf_ai_mem_parse_id_strict(csilk_get_param(c, "id"));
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
