#include "interfaces/http/controllers/ai_memory_controller_internal.h"
#include "application/budget/usecases.h"
#include "common/ledger_utils.h"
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

    csilk_json_t* list = budget_usecase_list(db_get_pool(), user_id, ledger_id);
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

    csilk_json_t* body = mf_bind_json(c);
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

    budget_upsert_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .category_id = db_get_int(body, "category_id"),
    };
    (void)db_get_decimal_str(body, "monthly_limit", cmd.monthly_limit_str, sizeof(cmd.monthly_limit_str));
    if (csilk_json_get(body, "alert_threshold_pct")) {
        (void)db_get_decimal_str(body,
                                 "alert_threshold_pct",
                                 cmd.alert_threshold_pct_str,
                                 sizeof(cmd.alert_threshold_pct_str));
    } else {
        snprintf(cmd.alert_threshold_pct_str, sizeof(cmd.alert_threshold_pct_str), "80");
    }

    char        note_buf[512] = {0};
    const char* raw_note = csilk_json_get_string(body, "note");
    if (raw_note && raw_note[0]) {
        snprintf(note_buf, sizeof(note_buf), "%s", raw_note);
    }
    cmd.note = note_buf;
    csilk_json_free(body);

    csilk_json_t*           saved = NULL;
    budget_usecase_result_t ures = {0};
    if (budget_usecase_upsert(db_get_pool(), &cmd, &saved, &ures) != 0) {
        mf_ai_mem_respond_usecase_err(c, ures.code, ures.message);
        return;
    }
    respond_ok(c, saved ? saved : csilk_json_object());
}

void
api_budgets_delete_handler(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    int64_t budget_id = mf_ai_mem_parse_id_strict(csilk_ctx_get_param(c, "id"));
    if (budget_id <= 0) {
        respond_bad_request(c, "无效的预算 ID");
        return;
    }

    budget_delete_cmd_t cmd = {
        .user_id = user_id,
        .budget_id = budget_id,
    };
    budget_usecase_result_t ures = {0};
    if (budget_usecase_delete(db_get_pool(), &cmd, &ures) != 0) {
        mf_ai_mem_respond_usecase_err(c, ures.code, ures.message);
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "deleted", (double)budget_id);
    respond_ok(c, resp);
}
