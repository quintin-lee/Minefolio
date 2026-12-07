#include "application/budget/usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/financial/decimal.h"
#include "domain/category/repository.h"
#include "infrastructure/repositories/budget_repo_impl.h"
#include "services/ai/memory/user_memory.h"
#include <stdio.h>
#include <string.h>

static void
set_res(budget_usecase_result_t* out_res, int code, const char* msg)
{
    if (!out_res) {
        return;
    }
    out_res->code = code;
    snprintf(out_res->message, sizeof(out_res->message), "%s", msg ? msg : "");
}

csilk_json_t*
budget_usecase_list(void* pool, int64_t user_id, int64_t ledger_id)
{
    return mf_budget_repo_list(pool, user_id, ledger_id);
}

int
budget_usecase_upsert(void*                       pool,
                      const budget_upsert_cmd_t*  cmd,
                      csilk_json_t**              out_saved,
                      budget_usecase_result_t*    out_res)
{
    if (out_saved) {
        *out_saved = NULL;
    }
    if (!pool || !cmd || cmd->user_id <= 0) {
        set_res(out_res, 1002, "参数错误");
        return -1;
    }
    if (cmd->category_id < 0) {
        set_res(out_res, 1002, "category_id 不能为负数");
        return -1;
    }

    decimal_t lim_d = decimal_zero();
    if (!cmd->monthly_limit_str[0] ||
        decimal_from_string(cmd->monthly_limit_str, &lim_d) != DECIMAL_OK ||
        !decimal_is_positive(lim_d)) {
        set_res(out_res, 1002, "monthly_limit 必须大于 0");
        return -1;
    }

    if (cmd->category_id > 0 &&
        mf_category_repo_exists(pool, cmd->user_id, cmd->ledger_id, cmd->category_id) <= 0) {
        set_res(out_res, 1003, "指定分类不存在");
        return -1;
    }

    char clean_note[256];
    ai_user_memory_sanitize_text(cmd->note ? cmd->note : "", clean_note, sizeof(clean_note));

    int64_t out_id = 0;
    if (mf_budget_repo_upsert_str(pool,
                                  cmd->user_id,
                                  cmd->ledger_id,
                                  cmd->category_id,
                                  cmd->monthly_limit_str,
                                  cmd->alert_threshold_pct_str,
                                  clean_note,
                                  &out_id) != 0 ||
        out_id <= 0) {
        set_res(out_res, 500, "保存预算失败");
        return -1;
    }

    if (out_saved) {
        *out_saved = mf_budget_repo_get_by_id(pool, cmd->user_id, out_id);
    }
    set_res(out_res, 0, "ok");
    return 0;
}

int
budget_usecase_delete(void*                      pool,
                      const budget_delete_cmd_t* cmd,
                      budget_usecase_result_t*   out_res)
{
    if (!pool || !cmd || cmd->user_id <= 0 || cmd->budget_id <= 0) {
        set_res(out_res, 1002, "无效的预算 ID");
        return -1;
    }

    csilk_json_t* cur = mf_budget_repo_get_by_id(pool, cmd->user_id, cmd->budget_id);
    if (!cur) {
        set_res(out_res, 1003, "预算条目不存在或无权限");
        return -1;
    }
    int64_t b_lid = db_get_int(cur, "ledger_id");
    csilk_json_free(cur);

    if (b_lid > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role((csilk_db_pool_t*)pool, b_lid, cmd->user_id, role, sizeof(role)) ||
            (strcmp(role, "owner") != 0 && strcmp(role, "editor") != 0)) {
            set_res(out_res, 1004, "Forbidden: editor permission required");
            return -1;
        }
    }

    if (mf_budget_repo_delete_by_id(pool, cmd->user_id, cmd->budget_id) != 0) {
        set_res(out_res, 1003, "预算条目不存在或无权限");
        return -1;
    }

    set_res(out_res, 0, "ok");
    return 0;
}
