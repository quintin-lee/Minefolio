#pragma once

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
