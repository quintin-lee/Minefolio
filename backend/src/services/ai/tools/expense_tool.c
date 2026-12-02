#include "services/ai/tools/expense_tool.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "services/ai/policy/confirmation.h"
#include "application/account/usecases.h"
#include "application/daily_expense/usecases.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "common/balance.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/ledger/ledger_engine.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char*
exec_get_daily_expenses(const ai_tool_t*         tool,
                        const ai_tool_context_t* ctx,
                        const csilk_json_t*      args)
{
    (void)tool;
    if (!ctx || !ctx->pool || ctx->user_id <= 0) {
        return strdup("{\"error\":\"invalid context\"}");
    }

    const char* start_date = args ? csilk_json_get_string(args, "start_date") : NULL;
    const char* end_date = args ? csilk_json_get_string(args, "end_date") : NULL;
    const char* expense_type = args ? csilk_json_get_string(args, "expense_type") : NULL;
    int64_t     page = 1;
    int64_t     page_size = 20;
    if (args) {
        double p = db_get_num(args, "page");
        if (p >= 1.0) {
            page = (int64_t)p;
        }
        double ps = db_get_num(args, "page_size");
        if (ps >= 1.0 && ps <= 100.0) {
            page_size = (int64_t)ps;
        }
    }

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t       total = 0;
    csilk_json_t* list = mf_ai_repo_daily_expense_list_ledger(ctx->pool,
                                                              ctx->user_id,
                                                              ledger_id,
                                                              page,
                                                              page_size,
                                                              start_date,
                                                              end_date,
                                                              0,
                                                              expense_type,
                                                              &total);

    bool ratio_only = (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY);
    if (ratio_only) {
        csilk_json_t* safe_rows = csilk_json_array();
        if (list && csilk_json_is_array(list)) {
            size_t n = csilk_json_array_size(list);
            for (size_t i = 0; i < n; i++) {
                const csilk_json_t* r = csilk_json_array_get(list, i);
                csilk_json_t*       o = csilk_json_object();
                const char*         ed = csilk_json_get_string(r, "expense_date");
                const char*         et = csilk_json_get_string(r, "expense_type");
                const char*         cn = csilk_json_get_string(r, "category_name");
                const char*         an = csilk_json_get_string(r, "asset_name");
                const char*         nt = csilk_json_get_string(r, "note");
                csilk_json_add_number(o, "id", (double)db_get_int(r, "id"));
                csilk_json_add_string(o, "expense_date", ed ? ed : "");
                csilk_json_add_string(o, "expense_type", et ? et : "expense");
                csilk_json_add_string(o, "category_name", cn ? cn : "");
                csilk_json_add_string(o, "asset_name", an ? an : "");
                if (nt && nt[0]) {
                    csilk_json_add_string(o, "note", nt);
                }
                csilk_json_array_append(safe_rows, o);
            }
            csilk_json_free(list);
        }
        csilk_json_t* res = csilk_json_object();
        csilk_json_add_string(res, "privacy_mode", "ratio_only");
        csilk_json_add_string(
            res,
            "notice",
            "纯比例模式已隐藏单笔金额，如需分析消费结构请使用 get_expense_by_category");
        csilk_json_add_number(res, "total", (double)total);
        csilk_json_add_number(res, "page", (double)page);
        csilk_json_add_number(res, "page_size", (double)page_size);
        csilk_json_add_array(res, "expenses", safe_rows);
        return ai_tool_json_serialize_free(res);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "total", (double)total);
    csilk_json_add_number(res, "page", (double)page);
    csilk_json_add_number(res, "page_size", (double)page_size);
    if (list) {
        csilk_json_add_array(res, "expenses", list);
    } else {
        csilk_json_add_array(res, "expenses", csilk_json_array());
    }

    size_t len = 0;
    char*  s = csilk_json_serialize(res, &len);
    csilk_json_free(res);
    return s;
}

static char*
exec_get_expense_by_category(const ai_tool_t*         tool,
                             const ai_tool_context_t* ctx,
                             const csilk_json_t*      args)
{
    (void)tool;
    if (!ctx || !ctx->pool || ctx->user_id <= 0) {
        return strdup("{\"error\":\"invalid context\"}");
    }

    char        month_pat[32] = {0};
    const char* m_in = args ? csilk_json_get_string(args, "month") : NULL;
    if (m_in && m_in[0]) {
        snprintf(month_pat, sizeof(month_pat), "%s%%", m_in);
    } else {
        time_t    now = time(NULL);
        struct tm tm_buf;
        localtime_r(&now, &tm_buf);
        snprintf(
            month_pat, sizeof(month_pat), "%04d-%02d%%", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1);
    }

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    csilk_json_t* list = mf_ai_repo_daily_expense_monthly_by_category_ledger(
        ctx->pool, ctx->user_id, ledger_id, month_pat);

    if (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY) {
        double total_exp = 0.0;
        double total_inc = 0.0;
        if (list && csilk_json_is_array(list)) {
            size_t n = csilk_json_array_size(list);
            for (size_t i = 0; i < n; i++) {
                const csilk_json_t* row = csilk_json_array_get(list, i);
                const char*         et = csilk_json_get_string(row, "expense_type");
                double              amt = db_get_num(row, "amount");
                if (amt > 0.0) {
                    if (et && strcmp(et, "income") == 0) {
                        total_inc += amt;
                    } else {
                        total_exp += amt;
                    }
                }
            }
        }
        csilk_json_t* ratio_cats = csilk_json_array();
        if (list && csilk_json_is_array(list)) {
            size_t n = csilk_json_array_size(list);
            for (size_t i = 0; i < n; i++) {
                const csilk_json_t* row = csilk_json_array_get(list, i);
                const char*         cn = csilk_json_get_string(row, "category_name");
                const char*         et = csilk_json_get_string(row, "expense_type");
                double              amt = db_get_num(row, "amount");
                bool                is_inc = (et && strcmp(et, "income") == 0);
                double              denom = is_inc ? total_inc : total_exp;
                double              share_pct =
                    (denom > 0.0 && amt > 0.0) ? round((amt / denom) * 10000.0) / 100.0 : 0.0;
                csilk_json_t* item = csilk_json_object();
                csilk_json_add_string(item, "category_name", cn ? cn : "未分类");
                csilk_json_add_string(item, "expense_type", et ? et : "expense");
                csilk_json_add_number(item, "share_pct", share_pct);
                if (csilk_json_get(row, "count")) {
                    csilk_json_add_number(item, "count", (double)db_get_int(row, "count"));
                }
                csilk_json_array_append(ratio_cats, item);
            }
            csilk_json_free(list);
        }
        csilk_json_t* res = csilk_json_object();
        csilk_json_add_string(res, "privacy_mode", "ratio_only");
        csilk_json_add_string(res, "month_pattern", month_pat);
        csilk_json_add_array(res, "categories", ratio_cats);
        return ai_tool_json_serialize_free(res);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_string(res, "month_pattern", month_pat);
    if (list) {
        csilk_json_add_array(res, "categories", list);
    } else {
        csilk_json_add_array(res, "categories", csilk_json_array());
    }

    size_t len = 0;
    char*  s = csilk_json_serialize(res, &len);
    csilk_json_free(res);
    return s;
}

static char*
exec_propose_daily_expense(const ai_tool_t*         tool,
                           const ai_tool_context_t* ctx,
                           const csilk_json_t*      args)
{
    (void)tool;
    if (!ctx || !ctx->pool || ctx->user_id <= 0) {
        return strdup("{\"error\":\"invalid context\"}");
    }

    const char* type = args ? csilk_json_get_string(args, "type") : "expense";
    if (!type || !type[0]) {
        type = "expense";
    }
    double      amount = db_get_num(args, "amount");
    const char* cat_name = args ? csilk_json_get_string(args, "category_name") : "";
    const char* asset_name = args ? csilk_json_get_string(args, "asset_name") : "";
    const char* date = args ? csilk_json_get_string(args, "date") : NULL;
    const char* note = args ? csilk_json_get_string(args, "note") : "";

    if (amount <= 0.0) {
        return strdup("{\"error\":\"amount must be positive\"}");
    }

    char date_buf[32];
    if (!date || !date[0]) {
        ai_tool_today_str(date_buf, sizeof(date_buf));
        date = date_buf;
    }

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t       matched_asset_id = 0;
    char          matched_asset_name[128] = "";
    int64_t       total_assets = 0;
    csilk_json_t* assets = mf_ai_repo_asset_list_ledger(
        ctx->pool, ctx->user_id, ledger_id, 1, 100, NULL, &total_assets);
    if (assets && csilk_json_is_array(assets)) {
        size_t asz = csilk_json_array_size(assets);
        for (size_t i = 0; i < asz; i++) {
            csilk_json_t* it = csilk_json_array_get(assets, i);
            const char*   name =
                csilk_json_get_string(it, "name") ? csilk_json_get_string(it, "name") : "";
            int64_t id = (int64_t)db_get_num(it, "id");
            if (i == 0 ||
                (asset_name && asset_name[0] && ai_tool_str_icontains(name, asset_name))) {
                matched_asset_id = id;
                strncpy(matched_asset_name, name, sizeof(matched_asset_name) - 1);
                if (asset_name && asset_name[0] && ai_tool_str_icontains(name, asset_name)) {
                    break;
                }
            }
        }
        csilk_json_free(assets);
    }

    int64_t       matched_cat_id = 0;
    char          matched_cat_name[128] = "";
    csilk_json_t* cats = mf_ai_repo_category_list(ctx->pool, ctx->user_id, type);
    if (cats && csilk_json_is_array(cats)) {
        size_t csz = csilk_json_array_size(cats);
        for (size_t i = 0; i < csz; i++) {
            csilk_json_t* it = csilk_json_array_get(cats, i);
            const char*   name =
                csilk_json_get_string(it, "name") ? csilk_json_get_string(it, "name") : "";
            int64_t id = (int64_t)db_get_num(it, "id");
            if (i == 0 || (cat_name && cat_name[0] && ai_tool_str_icontains(name, cat_name))) {
                matched_cat_id = id;
                strncpy(matched_cat_name, name, sizeof(matched_cat_name) - 1);
                if (cat_name && cat_name[0] && ai_tool_str_icontains(name, cat_name)) {
                    break;
                }
            }
        }
        csilk_json_free(cats);
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_string(proposed_args, "type", type);
    csilk_json_add_number(proposed_args, "amount", amount);
    csilk_json_add_string(proposed_args, "date", date);
    csilk_json_add_number(proposed_args, "category_id", (double)matched_cat_id);
    csilk_json_add_number(proposed_args, "asset_id", (double)matched_asset_id);
    csilk_json_add_string(proposed_args, "note", note ? note : "");

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "category_name", matched_cat_name);
    csilk_json_add_string(extra, "asset_name", matched_asset_name);

    char* out = ai_tool_propose_finalize(
        ctx, "daily_expense", "confirm_proposed_expense", AI_RISK_HIGH, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_expense(const ai_tool_t*         tool,
                              const ai_tool_context_t* ctx,
                              const csilk_json_t*      args)
{
    (void)tool;
    if (!ctx || !ctx->pool || ctx->user_id <= 0) {
        return strdup("{\"error\":\"invalid context\"}");
    }

    const char* type = args ? csilk_json_get_string(args, "type") : "expense";
    if (!type || !type[0]) {
        type = "expense";
    }
    double      amount = db_get_num(args, "amount");
    const char* date = args ? csilk_json_get_string(args, "date") : "";
    int64_t     category_id = (int64_t)db_get_num(args, "category_id");
    int64_t     asset_id = (int64_t)db_get_num(args, "asset_id");
    const char* note = args ? csilk_json_get_string(args, "note") : "";

    if (amount <= 0.0) {
        return strdup("{\"error\":\"amount must be positive\"}");
    }

    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_expense", args);
    if (verr) {
        return verr;
    }

    int64_t arg_lid = args ? db_get_int(args, "ledger_id") : 0;
    int64_t meta_lid = (ctx && ctx->metadata) ? db_get_int(ctx->metadata, "ledger_id") : 0;
    bool    meta_explicit =
        (ctx && ctx->metadata) ? csilk_json_get_bool(ctx->metadata, "ledger_id_explicit") : false;
    int64_t explicit_lid = arg_lid > 0 ? arg_lid : (meta_explicit ? meta_lid : 0);
    int64_t ledger_id = arg_lid > 0 ? arg_lid : meta_lid;

    if (asset_id > 0) {
        int64_t acct_lid = 0, acct_id = 0;
        if (asset_get_ledger_and_account(ctx->pool, asset_id, &acct_lid, &acct_id) != 0) {
            return strdup("{\"error\":\"asset not found\",\"code\":1003}");
        }
        if (explicit_lid > 0 && acct_lid > 0 && explicit_lid != acct_lid) {
            return strdup("{\"error\":\"Forbidden: 账本与资产所属账本不一致\",\"code\":1004}");
        }
        if (acct_lid > 0) {
            ledger_id = acct_lid;
        }
        int64_t chk_lid = ledger_id;
        if (chk_lid <= 0) {
            chk_lid = ledger_get_default(ctx->pool, ctx->user_id);
        }
        if (acct_id > 0 || chk_lid > 0) {
            int perm_chk = account_usecase_check_permission(
                ctx->pool, chk_lid, ctx->user_id, acct_id, MF_ACCOUNT_ACTION_WRITE_TX);
            if (perm_chk != 0) {
                return strdup("{\"error\":\"Forbidden: 关联账户无记账权限\",\"code\":1004}");
            }
        }
    } else if (ledger_id > 0) {
        int perm_chk = account_usecase_check_permission(
            ctx->pool, ledger_id, ctx->user_id, 0, MF_ACCOUNT_ACTION_WRITE_TX);
        if (perm_chk != 0) {
            return strdup("{\"error\":\"Forbidden: 账本无记账权限\",\"code\":1004}");
        }
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(ctx->pool, "ai_confirm_expense", &scope) != 0) {
        return strdup("{\"error\":\"failed to begin transaction\"}");
    }

    const char* arg_cur = args ? csilk_json_get_string(args, "currency") : NULL;
    char        eff_cur[16] = "CNY";
    if (asset_id <= 0 || asset_get_currency_for_user(
                             ctx->pool, ctx->user_id, asset_id, eff_cur, sizeof(eff_cur)) != 0) {
        if (arg_cur && arg_cur[0]) {
            snprintf(eff_cur, sizeof(eff_cur), "%s", arg_cur);
        }
    }

    int64_t de_id = mf_ai_repo_daily_expense_insert(ctx->pool,
                                                    ctx->user_id,
                                                    ledger_id,
                                                    date,
                                                    type,
                                                    amount,
                                                    eff_cur,
                                                    category_id,
                                                    asset_id,
                                                    note ? note : "");
    if (de_id <= 0) {
        db_tx_scope_rollback(ctx->pool, &scope);
        return strdup("{\"error\":\"failed to insert daily expense\"}");
    }

    if (asset_id > 0) {
        int     is_income = (strcmp(type, "income") == 0);
        money_t amt_m = db_get_money(args, "amount", currency_from_str(eff_cur));
        int     rc = ledger_apply_expense_dated(ctx->pool,
                                            ctx->user_id,
                                            asset_id,
                                            amt_m,
                                            is_income,
                                            de_id,
                                            "AI 记账确认",
                                            (date && date[0]) ? date : NULL);
        if (rc != 0) {
            db_tx_scope_rollback(ctx->pool, &scope);
            return strdup("{\"error\":\"failed to update linked asset balance\"}");
        }
    }

    if (db_tx_scope_commit(ctx->pool, &scope) != 0) {
        db_tx_scope_rollback(ctx->pool, &scope);
        return strdup("{\"error\":\"failed to commit transaction\"}");
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)de_id);
    csilk_json_add_string(res, "message", "记账成功，账户余额已同步更新");

    size_t len = 0;
    char*  s = csilk_json_serialize(res, &len);
    csilk_json_free(res);
    return s;
}

static char*
exec_propose_update_daily_expense(const ai_tool_t*         tool,
                                  const ai_tool_context_t* ctx,
                                  const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t exp_id = args ? db_get_int(args, "expense_id") : 0;
    if (exp_id <= 0 && args) {
        exp_id = db_get_int(args, "id");
    }
    if (exp_id <= 0) {
        return ai_tool_json_error("missing expense_id", 1002);
    }

    csilk_json_t* cur = mf_ai_repo_daily_expense_get(ctx->pool, ctx->user_id, exp_id);
    if (!cur) {
        return ai_tool_json_error("日常收支记录不存在或无权限", 1003);
    }

    int64_t cur_lid = db_get_int(cur, "ledger_id");
    char*   gerr = ai_tool_guard_record_access(ctx, args, cur_lid, db_get_int(cur, "account_id"));
    if (gerr) {
        csilk_json_free(cur);
        return gerr;
    }
    const char* cur_type = csilk_json_get_string(cur, "expense_type")
                               ? csilk_json_get_string(cur, "expense_type")
                               : "expense";
    double      cur_amt = db_get_num(cur, "amount");
    int64_t     cur_cat_id = db_get_int(cur, "category_id");
    const char* cur_cat_name = csilk_json_get_string(cur, "category_name")
                                   ? csilk_json_get_string(cur, "category_name")
                                   : "";
    int64_t     cur_asset_id = db_get_int(cur, "asset_id");
    const char* cur_asset_name =
        csilk_json_get_string(cur, "asset_name") ? csilk_json_get_string(cur, "asset_name") : "";
    const char* cur_date = csilk_json_get_string(cur, "expense_date")
                               ? csilk_json_get_string(cur, "expense_date")
                               : "";
    const char* cur_cur =
        csilk_json_get_string(cur, "currency") ? csilk_json_get_string(cur, "currency") : "CNY";
    const char* cur_note =
        csilk_json_get_string(cur, "note") ? csilk_json_get_string(cur, "note") : "";

    const char* in_type = args ? csilk_json_get_string(args, "expense_type") : NULL;
    const char* new_type = (in_type && in_type[0]) ? in_type : cur_type;
    if (strcmp(new_type, "expense") != 0 && strcmp(new_type, "income") != 0) {
        csilk_json_free(cur);
        return ai_tool_json_error("expense_type 必须为 expense 或 income", 1002);
    }

    double new_amt = (args && csilk_json_get(args, "amount") && db_get_num(args, "amount") > 0.0)
                         ? db_get_num(args, "amount")
                         : cur_amt;
    const char* in_date = args ? csilk_json_get_string(args, "expense_date") : NULL;
    const char* new_date = (in_date && in_date[0]) ? in_date : cur_date;
    const char* in_note = args ? csilk_json_get_string(args, "note") : NULL;
    const char* new_note =
        (args && csilk_json_get(args, "note")) ? (in_note ? in_note : "") : cur_note;

    int64_t new_cat_id = (args && db_get_int(args, "category_id") > 0)
                             ? db_get_int(args, "category_id")
                             : cur_cat_id;
    char    new_cat_name[128] = {0};
    snprintf(new_cat_name, sizeof(new_cat_name), "%s", cur_cat_name);
    const char* in_cat_name = args ? csilk_json_get_string(args, "category_name") : NULL;
    if ((args && db_get_int(args, "category_id") > 0) || (in_cat_name && in_cat_name[0])) {
        csilk_json_t* cats = mf_ai_repo_category_list(ctx->pool, ctx->user_id, new_type);
        bool          found_cat = false;
        if (cats && csilk_json_is_array(cats)) {
            for (size_t i = 0; i < csilk_json_array_size(cats); i++) {
                const csilk_json_t* c = csilk_json_array_get(cats, i);
                int64_t             cid = db_get_int(c, "id");
                const char*         cn = csilk_json_get_string(c, "name");
                if ((db_get_int(args, "category_id") > 0 &&
                     cid == db_get_int(args, "category_id")) ||
                    (in_cat_name && in_cat_name[0] && cn &&
                     ai_tool_str_icontains(cn, in_cat_name))) {
                    new_cat_id = cid;
                    snprintf(new_cat_name, sizeof(new_cat_name), "%s", cn ? cn : "");
                    found_cat = true;
                    break;
                }
            }
            csilk_json_free(cats);
        }
        if (in_cat_name && in_cat_name[0] && !found_cat) {
            csilk_json_free(cur);
            return ai_tool_json_error("未匹配到目标收支分类", 1003);
        }
    }

    int64_t new_asset_id =
        (args && db_get_int(args, "asset_id") > 0) ? db_get_int(args, "asset_id") : cur_asset_id;
    char new_asset_name[128] = {0};
    snprintf(new_asset_name, sizeof(new_asset_name), "%s", cur_asset_name);
    const char* in_asset_name = args ? csilk_json_get_string(args, "asset_name") : NULL;
    if ((args && db_get_int(args, "asset_id") > 0) || (in_asset_name && in_asset_name[0])) {
        int64_t       tot = 0;
        csilk_json_t* assets =
            mf_ai_repo_asset_list_ledger(ctx->pool, ctx->user_id, cur_lid, 1, 200, NULL, &tot);
        bool          found_a = false;
        if (assets && csilk_json_is_array(assets)) {
            for (size_t i = 0; i < csilk_json_array_size(assets); i++) {
                const csilk_json_t* a = csilk_json_array_get(assets, i);
                int64_t             aid = db_get_int(a, "id");
                const char*         an = csilk_json_get_string(a, "name");
                if ((db_get_int(args, "asset_id") > 0 && aid == db_get_int(args, "asset_id")) ||
                    (in_asset_name && in_asset_name[0] && an &&
                     ai_tool_str_icontains(an, in_asset_name))) {
                    new_asset_id = aid;
                    snprintf(new_asset_name, sizeof(new_asset_name), "%s", an ? an : "");
                    found_a = true;
                    break;
                }
            }
            csilk_json_free(assets);
        }
        if (in_asset_name && in_asset_name[0] && !found_a) {
            csilk_json_free(cur);
            return ai_tool_json_error("未匹配到目标支付账户", 1003);
        }
    }

    csilk_json_t* diff = csilk_json_array();
    ai_tool_diff_add(diff, "expense_type", "收支类型", cur_type, new_type, false);
    ai_tool_diff_add_num(diff, "amount", "金额", cur_amt, new_amt, "¥", 2, true);
    ai_tool_diff_add(diff, "category_name", "分类", cur_cat_name, new_cat_name, false);
    ai_tool_diff_add(diff, "asset_name", "账户", cur_asset_name, new_asset_name, false);
    ai_tool_diff_add(diff, "expense_date", "日期", cur_date, new_date, false);
    ai_tool_diff_add(diff, "note", "备注", cur_note, new_note, false);

    if (csilk_json_array_size(diff) == 0) {
        csilk_json_free(diff);
        csilk_json_free(cur);
        return ai_tool_json_error("未检测到需要修改的字段", 1002);
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)exp_id);
    csilk_json_add_number(proposed_args, "ledger_id", (double)cur_lid);
    csilk_json_add_string(proposed_args, "expense_type", new_type);
    csilk_json_add_number(proposed_args, "amount", new_amt);
    csilk_json_add_string(proposed_args, "currency", cur_cur);
    csilk_json_add_number(proposed_args, "category_id", (double)new_cat_id);
    csilk_json_add_number(proposed_args, "asset_id", (double)new_asset_id);
    csilk_json_add_string(proposed_args, "expense_date", new_date);
    csilk_json_add_string(proposed_args, "note", new_note);

    char summary[192];
    snprintf(summary,
             sizeof(summary),
             "流水 #%lld · %s ¥%.2f (%s)",
             (long long)exp_id,
             cur_cat_name[0] ? cur_cat_name : cur_type,
             cur_amt,
             cur_date);
    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "update");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "diff", diff);

    csilk_json_free(cur);

    ai_risk_level_t risk = (new_amt >= 50000.0) ? AI_RISK_HIGH : AI_RISK_MEDIUM;
    char*           out = ai_tool_propose_finalize(
        ctx, "update_daily_expense", "confirm_proposed_update_expense", risk, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_update_expense(const ai_tool_t*         tool,
                                     const ai_tool_context_t* ctx,
                                     const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_update_expense", args);
    if (verr) {
        return verr;
    }

    int64_t       exp_id = db_get_int(args, "id");
    csilk_json_t* cur = mf_ai_repo_daily_expense_get(ctx->pool, ctx->user_id, exp_id);
    if (!cur) {
        return ai_tool_json_error("日常收支记录不存在或无权限", 1003);
    }
    int64_t cur_lid = db_get_int(cur, "ledger_id");
    int64_t cur_acc_id = db_get_int(cur, "account_id");
    csilk_json_free(cur);
    char* gerr = ai_tool_guard_record_access(ctx, args, cur_lid, cur_acc_id);
    if (gerr) {
        return gerr;
    }
    int64_t new_asset_id = db_get_int(args, "asset_id");
    if (new_asset_id > 0) {
        gerr = ai_tool_guard_asset_access(ctx, args, cur_lid, new_asset_id);
        if (gerr) {
            return gerr;
        }
    }

    char        amt_buf[64] = {0};
    const char* amt_str = args ? db_get_decimal_str(args, "amount", amt_buf, sizeof(amt_buf)) : NULL;

    update_daily_expense_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = db_get_int(args, "ledger_id"),
        .id = db_get_int(args, "id"),
        .category_id = db_get_int(args, "category_id"),
        .asset_id = db_get_int(args, "asset_id"),
        .expense_type = csilk_json_get_string(args, "expense_type"),
        .amount = db_get_num(args, "amount"),
        .amount_str = amt_str,
        .currency = csilk_json_get_string(args, "currency"),
        .expense_date = csilk_json_get_string(args, "expense_date"),
        .note = csilk_json_get_string(args, "note"),
    };
    daily_expense_usecase_result_t ures = {0};
    if (daily_expense_usecase_update(ctx->pool, &cmd, NULL, &ures) != 0 || ures.code != 0) {
        return ai_tool_json_error(ures.message[0] ? ures.message : "更新收支失败",
                                  ures.code ? ures.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)cmd.id);
    csilk_json_add_string(res, "message", "日常收支已更新，关联账户余额已同步重算");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_delete_daily_expense(const ai_tool_t*         tool,
                                  const ai_tool_context_t* ctx,
                                  const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t exp_id = args ? db_get_int(args, "expense_id") : 0;
    if (exp_id <= 0 && args) {
        exp_id = db_get_int(args, "id");
    }
    if (exp_id <= 0) {
        return ai_tool_json_error("missing expense_id", 1002);
    }

    csilk_json_t* cur = mf_ai_repo_daily_expense_get(ctx->pool, ctx->user_id, exp_id);
    if (!cur) {
        return ai_tool_json_error("日常收支记录不存在或无权限", 1003);
    }

    int64_t cur_lid = db_get_int(cur, "ledger_id");
    char*   gerr = ai_tool_guard_record_access(ctx, args, cur_lid, db_get_int(cur, "account_id"));
    if (gerr) {
        csilk_json_free(cur);
        return gerr;
    }
    const char* cur_type = csilk_json_get_string(cur, "expense_type")
                               ? csilk_json_get_string(cur, "expense_type")
                               : "expense";
    double      cur_amt = db_get_num(cur, "amount");
    const char* cur_cat = csilk_json_get_string(cur, "category_name")
                              ? csilk_json_get_string(cur, "category_name")
                              : "—";
    const char* cur_asset =
        csilk_json_get_string(cur, "asset_name") ? csilk_json_get_string(cur, "asset_name") : "—";
    const char* cur_date = csilk_json_get_string(cur, "expense_date")
                               ? csilk_json_get_string(cur, "expense_date")
                               : "—";
    const char* cur_note =
        csilk_json_get_string(cur, "note") ? csilk_json_get_string(cur, "note") : "";

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)exp_id);
    csilk_json_add_number(proposed_args, "ledger_id", (double)cur_lid);

    char amt_buf[64], summary[256];
    snprintf(amt_buf, sizeof(amt_buf), "¥%.2f", cur_amt);
    snprintf(
        summary, sizeof(summary), "删除流水 #%lld · %s %s", (long long)exp_id, cur_cat, amt_buf);

    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "类型", strcmp(cur_type, "income") == 0 ? "收入" : "支出", false);
    ai_tool_detail_add(details, "金额", amt_buf, true);
    ai_tool_detail_add(details, "分类", cur_cat, false);
    ai_tool_detail_add(details, "账户", cur_asset, false);
    ai_tool_detail_add(details, "日期", cur_date, false);
    if (cur_note[0]) {
        ai_tool_detail_add(details, "备注", cur_note, false);
    }

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "delete");
    csilk_json_add_string(extra, "risk_level", "high");
    csilk_json_add_string(extra, "danger_warning", "删除后将同步回滚关联账户余额，且不可撤销");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "target_details", details);

    csilk_json_free(cur);

    char* out = ai_tool_propose_finalize(ctx,
                                         "delete_daily_expense",
                                         "confirm_proposed_delete_expense",
                                         AI_RISK_HIGH,
                                         proposed_args,
                                         extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_delete_expense(const ai_tool_t*         tool,
                                     const ai_tool_context_t* ctx,
                                     const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_delete_expense", args);
    if (verr) {
        return verr;
    }

    int64_t       id = db_get_int(args, "id");
    csilk_json_t* cur = mf_ai_repo_daily_expense_get(ctx->pool, ctx->user_id, id);
    if (!cur) {
        return ai_tool_json_error("日常收支记录不存在或无权限", 1003);
    }
    int64_t cur_lid = db_get_int(cur, "ledger_id");
    int64_t cur_acc_id = db_get_int(cur, "account_id");
    csilk_json_free(cur);
    char* gerr = ai_tool_guard_record_access(ctx, args, cur_lid, cur_acc_id);
    if (gerr) {
        return gerr;
    }
    int64_t ledger_id = db_get_int(args, "ledger_id");
    daily_expense_usecase_result_t ures = {0};
    if (daily_expense_usecase_delete(ctx->pool, ctx->user_id, ledger_id, id, &ures) != 0 ||
        ures.code != 0) {
        return ai_tool_json_error(ures.message[0] ? ures.message : "删除收支失败",
                                  ures.code ? ures.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)id);
    csilk_json_add_string(res, "message", "日常收支已删除，关联账户余额已回滚");
    return ai_tool_json_serialize_free(res);
}

static const ai_tool_spec_t s_expense_tool_specs[] = {
    {
     .name = "get_daily_expenses",
     .description = "查询当前用户的日常消费与收入流水列表",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_get_daily_expenses,
     .param_count = 5,
     .params =
            {
                AI_TOOL_PARAM("expense_type", "string", "筛选类型：expense 或 income"),
                AI_TOOL_PARAM("start_date", "string", "起始日期 YYYY-MM-DD 或 YYYY-MM-DD HH:MM:SS"),
                AI_TOOL_PARAM("end_date", "string", "截止日期 YYYY-MM-DD 或 YYYY-MM-DD HH:MM:SS"),
                AI_TOOL_PARAM("page", "integer", "当前页码，默认 1"),
                AI_TOOL_PARAM("page_size", "integer", "每页条数，默认 20"),
            }, },
    {
     .name = "get_expense_by_category",
     .description = "按分类汇总统计指定月份的日常消费支出分布",
     .permission = AI_PERM_READ,
     .risk = AI_RISK_LOW,
     .execute = exec_get_expense_by_category,
     .param_count = 1,
     .params =
            {
                AI_TOOL_PARAM("month", "string", "月份前缀，如 2026-09"),
            }, },
    {
     .name = "propose_daily_expense",
     .description = "日常记账拟录入，匹配账户与分类生成防篡改确认草案，返回待确认卡片数据。"
                       "成功后必须将返回的 draft_token/category_id/asset_id/amount/type/"
                       "date/note 填入 ```action 卡片（action_type: daily_expense）展示给用户",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_MEDIUM,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_daily_expense,
     .param_count = 6,
     .params =
            {
                AI_TOOL_PARAM_REQ("amount", "number", "记账金额"),
                AI_TOOL_PARAM("type", "string", "类型：expense 或 income，默认 expense"),
                AI_TOOL_PARAM("category_name", "string", "消费分类名称（如 餐饮、购物、交通）"),
                AI_TOOL_PARAM("asset_name", "string", "支付账户名称（如 微信零钱、招行储蓄卡）"),
                AI_TOOL_PARAM("date", "string", "日期 YYYY-MM-DD 或 YYYY-MM-DD HH:MM:SS，默认为今天"),
                AI_TOOL_PARAM("note", "string", "备注说明"),
            }, },
    {
     .name = "confirm_proposed_expense",
     .description = "用户确认执行日常记账，验证确认令牌并原子入库与扣减账户余额",
     .action_type = "daily_expense",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_expense,
     .param_count = 7,
     .params =
            {
                AI_TOOL_PARAM_REQ("amount", "number", "记账金额"),
                AI_TOOL_PARAM("type", "string", "类型：expense 或 income"),
                AI_TOOL_PARAM("date", "string", "记账日期 YYYY-MM-DD 或 YYYY-MM-DD HH:MM:SS"),
                AI_TOOL_PARAM("category_id", "integer", "分类 ID"),
                AI_TOOL_PARAM("asset_id", "integer", "支付账户 ID"),
                AI_TOOL_PARAM("note", "string", "备注说明"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
    {
     .name = "propose_update_daily_expense",
     .description =
            "拟修改指定日常收支流水（金额/分类/账户/日期/备注等），自动合并原记录生成字段 Diff "
            "确认卡片（action_type: update_daily_expense）", .permission = AI_PERM_WRITE,
     .risk = AI_RISK_MEDIUM,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_update_daily_expense,
     .param_count = 9,
     .params =
            {
                AI_TOOL_PARAM_REQ("expense_id", "integer", "待修改日常收支记录 ID"),
                AI_TOOL_PARAM("amount", "number", "新金额"),
                AI_TOOL_PARAM("expense_type", "string", "新类型：expense 或 income"),
                AI_TOOL_PARAM("category_id", "integer", "新分类 ID"),
                AI_TOOL_PARAM("category_name", "string", "新分类名称"),
                AI_TOOL_PARAM("asset_id", "integer", "新支付账户 ID"),
                AI_TOOL_PARAM("asset_name", "string", "新支付账户名称"),
                AI_TOOL_PARAM("expense_date", "string", "新日期 YYYY-MM-DD 或 YYYY-MM-DD HH:MM:SS"),
                AI_TOOL_PARAM("note", "string", "新备注"),
            }, },
    {
     .name = "confirm_proposed_update_expense",
     .description = "用户确认更新日常收支并同步调整余额",
     .action_type = "update_daily_expense",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_update_expense,
     .param_count = 10,
     .params =
            {
                AI_TOOL_PARAM_REQ("id", "integer", "收支 ID"),
                AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
                AI_TOOL_PARAM_REQ("expense_type", "string", "类型"),
                AI_TOOL_PARAM_REQ("amount", "number", "金额"),
                AI_TOOL_PARAM("currency", "string", "币种"),
                AI_TOOL_PARAM_REQ("category_id", "integer", "分类 ID"),
                AI_TOOL_PARAM_REQ("asset_id", "integer", "账户 ID"),
                AI_TOOL_PARAM_REQ("expense_date", "string", "日期"),
                AI_TOOL_PARAM("note", "string", "备注"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
    {
     .name = "propose_delete_daily_expense",
     .description =
            "拟删除指定日常收支流水，生成高危确认卡片（action_type: delete_daily_expense）",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .execute = exec_propose_delete_daily_expense,
     .param_count = 1,
     .params =
            {
                AI_TOOL_PARAM_REQ("expense_id", "integer", "待删除日常收支记录 ID"),
            }, },
    {
     .name = "confirm_proposed_delete_expense",
     .description = "用户确认删除日常收支并回滚余额",
     .action_type = "delete_daily_expense",
     .permission = AI_PERM_WRITE,
     .risk = AI_RISK_HIGH,
     .is_mutation = true,
     .requires_id = true,
     .internal_only = true,
     .execute = exec_confirm_proposed_delete_expense,
     .param_count = 3,
     .params =
            {
                AI_TOOL_PARAM_REQ("id", "integer", "收支 ID"),
                AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
                AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
            }, },
};

void
ai_tool_expense_register_all(void)
{
    ai_tool_register_specs(s_expense_tool_specs,
                           sizeof(s_expense_tool_specs) / sizeof(s_expense_tool_specs[0]));
}
