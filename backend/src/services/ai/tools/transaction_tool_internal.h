#pragma once

static char*
exec_get_transactions(const ai_tool_t* tool, const ai_tool_context_t* ctx, const csilk_json_t* args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* type = args ? csilk_json_get_string(args, "transaction_type") : NULL;
    int64_t     page = 1, page_size = 20;
    ai_tool_parse_pagination(args, 20, 100, &page, &page_size);

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t       total = 0;
    csilk_json_t* list = mf_ai_repo_transaction_list_ledger(
        ctx->pool, ctx->user_id, ledger_id, page, page_size, type, &total);

    if (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY) {
        csilk_json_t* safe_rows = csilk_json_array();
        if (list && csilk_json_is_array(list)) {
            size_t n = csilk_json_array_size(list);
            for (size_t i = 0; i < n; i++) {
                const csilk_json_t* r = csilk_json_array_get(list, i);
                csilk_json_t*       o = csilk_json_object();
                const char*         dt = csilk_json_get_string(r, "transaction_date");
                if (!dt || !dt[0]) {
                    dt = csilk_json_get_string(r, "date");
                }
                const char* tt = csilk_json_get_string(r, "transaction_type");
                const char* an = csilk_json_get_string(r, "asset_name");
                const char* nt = csilk_json_get_string(r, "note");
                csilk_json_add_number(o, "id", (double)db_get_int(r, "id"));
                csilk_json_add_string(o, "transaction_date", dt ? dt : "");
                csilk_json_add_string(o, "transaction_type", tt ? tt : "");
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
        csilk_json_add_number(res, "total", (double)total);
        csilk_json_add_number(res, "page", (double)page);
        csilk_json_add_number(res, "page_size", (double)page_size);
        csilk_json_add_array(res, "transactions", safe_rows);
        return ai_tool_json_serialize_free(res);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "total", (double)total);
    csilk_json_add_number(res, "page", (double)page);
    csilk_json_add_number(res, "page_size", (double)page_size);
    csilk_json_add_array(res, "transactions", list ? list : csilk_json_array());
    return ai_tool_json_serialize_free(res);
}

static char*
exec_get_expense_trend(const ai_tool_t*         tool,
                       const ai_tool_context_t* ctx,
                       const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int months = 6;
    if (args) {
        double m = db_get_num(args, "months");
        if (m >= 1.0 && m <= 24.0) {
            months = (int)m;
        }
    }

    int64_t ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int     sql_lim = (months < 24) ? (months + 1) : 24;
    char    uid_str[32], lid_str[32], lim_str[16];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)ctx->user_id);
    snprintf(lim_str, sizeof(lim_str), "%d", sql_lim);

    csilk_json_t* trend = NULL;
    if (ledger_id > 0) {
        snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
        const char* p[] = {lid_str, uid_str, uid_str, uid_str, uid_str, uid_str, lim_str, NULL};
        trend = csilk_db_query_param_json(
            ctx->pool,
            "SELECT substr(CAST(de.expense_date AS TEXT), 1, 7) as month, "
            "       SUM(CASE WHEN de.expense_type='income' THEN de.amount ELSE 0 END) as income, "
            "       SUM(CASE WHEN de.expense_type='expense' THEN de.amount ELSE 0 END) as expense "
            "FROM daily_expenses de LEFT JOIN assets _ra ON de.asset_id = _ra.id "
            "WHERE " MF_LEDGER_SHARED_ACCESS_SQL("de") " AND " MF_RBAC_ASSET_UNMASKED_SQL("_ra") " "
            "GROUP BY substr(CAST(de.expense_date AS TEXT), 1, 7) "
            "ORDER BY month DESC LIMIT ?",
            p);
    } else {
        const char* p[] = {uid_str, uid_str, uid_str, lim_str, NULL};
        trend = csilk_db_query_param_json(
            ctx->pool,
            "SELECT substr(CAST(de.expense_date AS TEXT), 1, 7) as month, "
            "       SUM(CASE WHEN de.expense_type='income' THEN de.amount ELSE 0 END) as income, "
            "       SUM(CASE WHEN de.expense_type='expense' THEN de.amount ELSE 0 END) as expense "
            "FROM daily_expenses de LEFT JOIN assets _ra ON de.asset_id = _ra.id "
            "WHERE de.user_id=? AND " MF_RBAC_ASSET_UNMASKED_SQL(
                "_ra") " "
                       "GROUP BY substr(CAST(de.expense_date AS TEXT), 1, 7) "
                       "ORDER BY month DESC LIMIT ?",
            p);
    }

    if (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY) {
        csilk_json_t* ratio_trend = csilk_json_array();
        if (trend && csilk_json_is_array(trend)) {
            size_t n = csilk_json_array_size(trend);
            size_t lim = n > (size_t)months ? (size_t)months : n;
            for (size_t i = 0; i < lim; i++) {
                const csilk_json_t* cur = csilk_json_array_get(trend, i);
                const char*         mo = csilk_json_get_string(cur, "month");
                double              inc = db_get_num(cur, "income");
                double              exp = db_get_num(cur, "expense");
                double              savings_rate_pct =
                    inc > 0.0 ? round(((inc - exp) / inc) * 10000.0) / 100.0 : 0.0;
                double exp_to_inc_pct = inc > 0.0 ? round((exp / inc) * 10000.0) / 100.0 : 0.0;

                csilk_json_t* item = csilk_json_object();
                csilk_json_add_string(item, "month", mo ? mo : "");
                csilk_json_add_number(item, "savings_rate_pct", savings_rate_pct);
                csilk_json_add_number(item, "expense_to_income_pct", exp_to_inc_pct);

                if (i + 1 < n) {
                    const csilk_json_t* prev = csilk_json_array_get(trend, i + 1);
                    double              p_exp = db_get_num(prev, "expense");
                    double              p_inc = db_get_num(prev, "income");
                    if (p_exp > 0.0) {
                        csilk_json_add_number(item,
                                              "expense_mom_pct",
                                              round(((exp - p_exp) / p_exp) * 10000.0) / 100.0);
                    }
                    if (p_inc > 0.0) {
                        csilk_json_add_number(item,
                                              "income_mom_pct",
                                              round(((inc - p_inc) / p_inc) * 10000.0) / 100.0);
                    }
                }
                csilk_json_array_append(ratio_trend, item);
            }
            csilk_json_free(trend);
        }
        csilk_json_t* res = csilk_json_object();
        csilk_json_add_string(res, "privacy_mode", "ratio_only");
        csilk_json_add_number(res, "months", (double)months);
        csilk_json_add_array(res, "trend", ratio_trend);
        return ai_tool_json_serialize_free(res);
    }

    csilk_json_t* out_trend = csilk_json_array();
    if (trend && csilk_json_is_array(trend)) {
        size_t n = csilk_json_array_size(trend);
        size_t lim = n > (size_t)months ? (size_t)months : n;
        for (size_t i = 0; i < lim; i++) {
            csilk_json_array_append(out_trend, csilk_json_copy(csilk_json_array_get(trend, i)));
        }
        csilk_json_free(trend);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "months", (double)months);
    csilk_json_add_array(res, "trend", out_trend);
    return ai_tool_json_serialize_free(res);
}

static bool
match_asset_strict(const csilk_json_t* assets,
                   int64_t             provided_id,
                   const char*         provided_name,
                   int64_t*            out_id,
                   char*               out_name,
                   size_t              out_name_sz)
{
    if (out_id) {
        *out_id = 0;
    }
    if (out_name && out_name_sz > 0) {
        out_name[0] = '\0';
    }
    if (!assets || !csilk_json_is_array(assets)) {
        return false;
    }
    size_t asz = csilk_json_array_size(assets);
    if (provided_id > 0) {
        for (size_t i = 0; i < asz; i++) {
            const csilk_json_t* it = csilk_json_array_get(assets, i);
            int64_t             id = (int64_t)db_get_num(it, "id");
            if (id == provided_id) {
                if (out_id) {
                    *out_id = id;
                }
                const char* n = csilk_json_get_string(it, "name");
                if (out_name && out_name_sz > 0) {
                    snprintf(out_name, out_name_sz, "%s", n ? n : "");
                }
                return true;
            }
        }
    }
    if (provided_name && provided_name[0]) {
        for (size_t i = 0; i < asz; i++) {
            const csilk_json_t* it = csilk_json_array_get(assets, i);
            const char*         n = csilk_json_get_string(it, "name");
            if (n && ai_tool_str_icontains(n, provided_name)) {
                if (out_id) {
                    *out_id = (int64_t)db_get_num(it, "id");
                }
                if (out_name && out_name_sz > 0) {
                    snprintf(out_name, out_name_sz, "%s", n);
                }
                return true;
            }
        }
    }
    return false;
}

static char*
exec_propose_transaction(const ai_tool_t*         tool,
                         const ai_tool_context_t* ctx,
                         const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* tx_type = args ? csilk_json_get_string(args, "transaction_type") : NULL;
    double      amount = args ? db_get_num(args, "amount") : 0.0;
    int64_t     asset_id_in = args ? db_get_int(args, "asset_id") : 0;
    const char* asset_name_in = args ? csilk_json_get_string(args, "asset_name") : NULL;
    int64_t     linked_id_in = args ? db_get_int(args, "linked_asset_id") : 0;
    const char* linked_name_in = args ? csilk_json_get_string(args, "linked_asset_name") : NULL;
    double      quantity = args ? db_get_num(args, "quantity") : 0.0;
    double      price = args ? db_get_num(args, "price") : 0.0;
    double      fee = args ? db_get_num(args, "fee") : 0.0;
    const char* date = args ? csilk_json_get_string(args, "date") : NULL;
    const char* note = args ? csilk_json_get_string(args, "note") : NULL;

    if (!tx_type || !tx_type[0]) {
        return ai_tool_json_error("transaction_type is required", 1002);
    }
    if (amount <= 0.0) {
        return ai_tool_json_error("amount must be positive", 1002);
    }
    if (quantity < 0.0 || price < 0.0 || fee < 0.0) {
        return ai_tool_json_error("quantity, price and fee cannot be negative", 1002);
    }
    if (quantity > 0.0 && price <= 0.0) {
        price = amount / quantity;
    } else if (price > 0.0 && quantity <= 0.0) {
        quantity = amount / price;
    }

    char date_buf[32];
    if (!date || !date[0]) {
        ai_tool_today_str(date_buf, sizeof(date_buf));
        date = date_buf;
    }

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t       total_assets = 0;
    csilk_json_t* assets = mf_ai_repo_asset_list_ledger(
        ctx->pool, ctx->user_id, ledger_id, 1, 200, NULL, &total_assets);

    int64_t matched_asset_id = 0;
    char    matched_asset_name[128] = {0};
    if (!match_asset_strict(assets,
                            asset_id_in,
                            asset_name_in,
                            &matched_asset_id,
                            matched_asset_name,
                            sizeof(matched_asset_name))) {
        if (assets) {
            csilk_json_free(assets);
        }
        return ai_tool_json_error(
            "未匹配到目标资产，请先通过 get_assets 确认 asset_id 或 asset_name", 1003);
    }

    int64_t matched_linked_id = 0;
    char    matched_linked_name[128] = {0};
    if (linked_id_in > 0 || (linked_name_in && linked_name_in[0])) {
        if (!match_asset_strict(assets,
                                linked_id_in,
                                linked_name_in,
                                &matched_linked_id,
                                matched_linked_name,
                                sizeof(matched_linked_name))) {
            if (assets) {
                csilk_json_free(assets);
            }
            return ai_tool_json_error("未匹配到关联资金账户", 1003);
        }
        if (matched_linked_id == matched_asset_id) {
            if (assets) {
                csilk_json_free(assets);
            }
            return ai_tool_json_error("关联资金账户不能与目标资产相同", 1002);
        }
    }
    if (assets) {
        csilk_json_free(assets);
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_string(proposed_args, "transaction_type", tx_type);
    csilk_json_add_number(proposed_args, "amount", amount);
    csilk_json_add_number(proposed_args, "asset_id", (double)matched_asset_id);
    csilk_json_add_number(proposed_args, "linked_asset_id", (double)matched_linked_id);
    csilk_json_add_number(proposed_args, "quantity", quantity);
    csilk_json_add_number(proposed_args, "price", price);
    csilk_json_add_number(proposed_args, "fee", fee);
    csilk_json_add_string(proposed_args, "date", date);
    csilk_json_add_string(proposed_args, "note", note ? note : "");

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "asset_name", matched_asset_name);
    csilk_json_add_string(extra, "linked_asset_name", matched_linked_name);

    ai_risk_level_t risk = (amount >= 50000.0) ? AI_RISK_CRITICAL : AI_RISK_HIGH;
    char*           out = ai_tool_propose_finalize(
        ctx, "transaction", "confirm_proposed_transaction", risk, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}
