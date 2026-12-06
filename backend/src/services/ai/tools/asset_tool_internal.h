#pragma once

static char*
exec_get_assets(const ai_tool_t* tool, const ai_tool_context_t* ctx, const csilk_json_t* args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* type = args ? csilk_json_get_string(args, "asset_type") : NULL;
    int64_t     page = 1, page_size = 20;
    ai_tool_parse_pagination(args, 20, 100, &page, &page_size);

    int64_t total = 0;
    int64_t account_id = 0;
    if (args) {
        double ac = db_get_num(args, "account_id");
        if (ac >= 1.0) {
            account_id = (int64_t)ac;
        }
    }
    int64_t ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    csilk_json_t* list = asset_list_filtered((csilk_db_pool_t*)ctx->pool,
                                             ctx->user_id,
                                             0,
                                             ledger_id,
                                             page,
                                             page_size,
                                             NULL,
                                             type,
                                             account_id,
                                             &total);

    bool ratio_only = (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY);
    if (ratio_only) {
        int64_t       all_tot = 0;
        csilk_json_t* all_assets =
            mf_ai_repo_asset_list_ledger(ctx->pool, ctx->user_id, ledger_id, 1, 500, NULL, &all_tot);
        double pos_sum = 0.0;
        double liab_sum = 0.0;
        if (all_assets && csilk_json_is_array(all_assets)) {
            size_t an = csilk_json_array_size(all_assets);
            for (size_t i = 0; i < an; i++) {
                const csilk_json_t* a = csilk_json_array_get(all_assets, i);
                const char*         at = csilk_json_get_string(a, "asset_type");
                double              val = db_get_num(a, "current_value");
                if (val == 0.0) {
                    val = db_get_num(a, "balance");
                }
                if (at && (strcmp(at, "loan") == 0 || strcmp(at, "credit_card") == 0 ||
                           strcmp(at, "other_liability") == 0)) {
                    liab_sum += val;
                } else if (val > 0.0) {
                    pos_sum += val;
                }
            }
            csilk_json_free(all_assets);
        }

        csilk_json_t* ratio_assets = csilk_json_array();
        if (list && csilk_json_is_array(list)) {
            size_t n = csilk_json_array_size(list);
            for (size_t i = 0; i < n; i++) {
                const csilk_json_t* a = csilk_json_array_get(list, i);
                const char*         at = csilk_json_get_string(a, "asset_type");
                const char*         nm = csilk_json_get_string(a, "name");
                const char*         cur = csilk_json_get_string(a, "currency");
                const char*         sym = csilk_json_get_string(a, "symbol");
                const char*         aname = csilk_json_get_string(a, "account_name");
                bool is_liab = at && (strcmp(at, "loan") == 0 || strcmp(at, "credit_card") == 0 ||
                                      strcmp(at, "other_liability") == 0);
                double val = db_get_num(a, "current_value");
                if (val == 0.0) {
                    val = db_get_num(a, "balance");
                }
                double cost_basis = db_get_num(a, "cost_basis");
                double denom = is_liab ? liab_sum : pos_sum;
                double weight_pct =
                    (denom > 0.0 && val > 0.0) ? round((val / denom) * 10000.0) / 100.0 : 0.0;

                csilk_json_t* item = csilk_json_object();
                csilk_json_add_number(item, "id", (double)db_get_int(a, "id"));
                csilk_json_add_string(item, "name", nm ? nm : "");
                csilk_json_add_string(item, "asset_type", at ? at : "");
                csilk_json_add_string(item, "currency", cur ? cur : "CNY");
                if (sym && sym[0]) {
                    csilk_json_add_string(item, "symbol", sym);
                }
                if (db_get_int(a, "account_id") > 0) {
                    csilk_json_add_number(item, "account_id", (double)db_get_int(a, "account_id"));
                }
                if (aname && aname[0]) {
                    csilk_json_add_string(item, "account_name", aname);
                }
                csilk_json_add_bool(item, "is_liability", is_liab);
                csilk_json_add_number(item, "weight_pct", weight_pct);
                if (!is_liab && cost_basis > 0.0) {
                    double ret_pct = round(((val - cost_basis) / cost_basis) * 10000.0) / 100.0;
                    csilk_json_add_number(item, "return_pct", ret_pct);
                }
                csilk_json_array_append(ratio_assets, item);
            }
            csilk_json_free(list);
        }

        csilk_json_t* res = csilk_json_object();
        csilk_json_add_string(res, "privacy_mode", "ratio_only");
        csilk_json_add_number(res, "total", (double)total);
        csilk_json_add_number(res, "page", (double)page);
        csilk_json_add_number(res, "page_size", (double)page_size);
        csilk_json_add_array(res, "assets", ratio_assets);
        return ai_tool_json_serialize_free(res);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "total", (double)total);
    csilk_json_add_number(res, "page", (double)page);
    csilk_json_add_number(res, "page_size", (double)page_size);
    if (list) {
        csilk_json_add_array(res, "assets", list);
    } else {
        csilk_json_add_array(res, "assets", csilk_json_array());
    }

    size_t len = 0;
    char*  s = csilk_json_serialize(res, &len);
    csilk_json_free(res);
    return s;
}

static char*
exec_get_asset_detail(const ai_tool_t* tool, const ai_tool_context_t* ctx, const csilk_json_t* args)
{
    (void)tool;
    if (!ctx || !ctx->pool || ctx->user_id <= 0) {
        return strdup("{\"error\":\"invalid context\"}");
    }

    int64_t id = (int64_t)db_get_num(args, "asset_id");
    if (id <= 0) {
        id = (int64_t)db_get_num(args, "id");
    }
    if (id <= 0) {
        return strdup("{\"error\":\"missing or invalid asset_id\"}");
    }

    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    csilk_json_t* cur = mf_ai_repo_asset_get_ledger(ctx->pool, ctx->user_id, ledger_id, id);
    if (!cur || csilk_json_array_size(cur) == 0) {
        if (cur) {
            csilk_json_free(cur);
        }
        return strdup("{\"error\":\"asset not found\"}");
    }
    const csilk_json_t* raw_det = csilk_json_array_get(cur, 0);
    csilk_json_t*       ph = mf_ai_repo_price_history_list(ctx->pool, ctx->user_id, id, 10);

    if (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY) {
        int64_t       all_tot = 0;
        csilk_json_t* all_assets =
            mf_ai_repo_asset_list_ledger(ctx->pool, ctx->user_id, ledger_id, 1, 500, NULL, &all_tot);
        double pos_sum = 0.0;
        double liab_sum = 0.0;
        if (all_assets && csilk_json_is_array(all_assets)) {
            size_t an = csilk_json_array_size(all_assets);
            for (size_t i = 0; i < an; i++) {
                const csilk_json_t* a = csilk_json_array_get(all_assets, i);
                const char*         at = csilk_json_get_string(a, "asset_type");
                double              val = db_get_num(a, "current_value");
                if (val == 0.0) {
                    val = db_get_num(a, "balance");
                }
                if (at && (strcmp(at, "loan") == 0 || strcmp(at, "credit_card") == 0 ||
                           strcmp(at, "other_liability") == 0)) {
                    liab_sum += val;
                } else if (val > 0.0) {
                    pos_sum += val;
                }
            }
            csilk_json_free(all_assets);
        }

        const char* at = csilk_json_get_string(raw_det, "asset_type");
        const char* nm = csilk_json_get_string(raw_det, "name");
        const char* cur_code = csilk_json_get_string(raw_det, "currency");
        const char* sym = csilk_json_get_string(raw_det, "symbol");
        const char* note = csilk_json_get_string(raw_det, "note");
        const char* upd = csilk_json_get_string(raw_det, "updated_at");
        bool        is_liab = at && (strcmp(at, "loan") == 0 || strcmp(at, "credit_card") == 0 ||
                              strcmp(at, "other_liability") == 0);
        double      val = db_get_num(raw_det, "current_value");
        if (val == 0.0) {
            val = db_get_num(raw_det, "balance");
        }
        double cost_basis = db_get_num(raw_det, "cost_basis");
        double denom = is_liab ? liab_sum : pos_sum;
        double weight_pct =
            (denom > 0.0 && val > 0.0) ? round((val / denom) * 10000.0) / 100.0 : 0.0;

        csilk_json_t* asset_obj = csilk_json_object();
        csilk_json_add_number(asset_obj, "id", (double)db_get_int(raw_det, "id"));
        csilk_json_add_string(asset_obj, "name", nm ? nm : "");
        csilk_json_add_string(asset_obj, "asset_type", at ? at : "");
        csilk_json_add_string(asset_obj, "currency", cur_code ? cur_code : "CNY");
        if (sym && sym[0]) {
            csilk_json_add_string(asset_obj, "symbol", sym);
        }
        if (note && note[0]) {
            csilk_json_add_string(asset_obj, "note", note);
        }
        if (upd && upd[0]) {
            csilk_json_add_string(asset_obj, "updated_at", upd);
        }
        csilk_json_add_bool(asset_obj, "is_liability", is_liab);
        csilk_json_add_number(asset_obj, "weight_pct", weight_pct);
        if (!is_liab && cost_basis > 0.0) {
            csilk_json_add_number(
                asset_obj, "return_pct", round(((val - cost_basis) / cost_basis) * 10000.0) / 100.0);
        }
        csilk_json_free(cur);

        csilk_json_t* res = csilk_json_object();
        csilk_json_add_string(res, "privacy_mode", "ratio_only");
        csilk_json_add_object(res, "asset", asset_obj);
        if (ph) {
            csilk_json_add_array(res, "price_history", ph);
        }
        return ai_tool_json_serialize_free(res);
    }

    csilk_json_t* detail = csilk_json_copy((csilk_json_t*)raw_det);
    csilk_json_free(cur);

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_object(res, "asset", detail);
    if (ph) {
        csilk_json_add_array(res, "price_history", ph);
    }

    size_t len = 0;
    char*  s = csilk_json_serialize(res, &len);
    csilk_json_free(res);
    return s;
}

static char*
exec_get_asset_breakdown(const ai_tool_t*         tool,
                         const ai_tool_context_t* ctx,
                         const csilk_json_t*      args)
{
    (void)tool;
    (void)args;
    if (!ctx || !ctx->pool || ctx->user_id <= 0) {
        return strdup("{\"error\":\"invalid context\"}");
    }

    bool          ratio_only = (ai_tool_effective_privacy_mode(ctx) == AI_PRIVACY_RATIO_ONLY);
    int64_t       ledger_id = ai_tool_resolve_ledger_id(ctx, args, false);
    int64_t       total = 0;
    csilk_json_t* list =
        mf_ai_repo_asset_list_ledger(ctx->pool, ctx->user_id, ledger_id, 1, 200, NULL, &total);

    double        total_assets = 0.0;
    double        total_liabilities = 0.0;
    csilk_json_t* breakdown = csilk_json_array();

    if (list && csilk_json_is_array(list)) {
        size_t n = csilk_json_array_size(list);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* a = csilk_json_array_get(list, i);
            const char*   type = csilk_json_get_string(a, "asset_type")
                                     ? csilk_json_get_string(a, "asset_type")
                                     : "";
            const char*   name =
                csilk_json_get_string(a, "name") ? csilk_json_get_string(a, "name") : "";
            double val = db_get_num(a, "current_value");
            if (val == 0.0) {
                val = db_get_num(a, "balance");
            }

            bool is_liab = (strcmp(type, "loan") == 0 || strcmp(type, "credit_card") == 0 ||
                            strcmp(type, "other_liability") == 0);
            if (is_liab) {
                total_liabilities += val;
            } else {
                total_assets += val;
            }

            csilk_json_t* item = csilk_json_object();
            csilk_json_add_string(item, "name", name);
            csilk_json_add_string(item, "type", type);
            csilk_json_add_number(item, "amount", val);
            csilk_json_add_bool(item, "is_liability", is_liab);
            csilk_json_array_append(breakdown, item);
        }
        csilk_json_free(list);
    }

    double net_worth = total_assets - total_liabilities;
    if (ratio_only) {
        typedef struct {
            char   type[48];
            double sum;
        } type_agg_t;
        type_agg_t    aggs[32];
        int           agg_cnt = 0;
        csilk_json_t* ratio_breakdown = csilk_json_array();
        size_t        bn = csilk_json_array_size(breakdown);
        for (size_t i = 0; i < bn; i++) {
            const csilk_json_t* it = csilk_json_array_get(breakdown, i);
            const char*         nm = csilk_json_get_string(it, "name");
            const char*         tp = csilk_json_get_string(it, "type");
            double              amt = db_get_num(it, "amount");
            bool                is_liab = csilk_json_get_bool(it, "is_liability");
            double              denom = is_liab ? total_liabilities : total_assets;
            double wp = (denom > 0.0 && amt > 0.0) ? round((amt / denom) * 10000.0) / 100.0 : 0.0;

            csilk_json_t* ritem = csilk_json_object();
            csilk_json_add_string(ritem, "name", nm ? nm : "");
            csilk_json_add_string(ritem, "type", tp ? tp : "");
            csilk_json_add_number(ritem, "weight_pct", wp);
            csilk_json_add_bool(ritem, "is_liability", is_liab);
            csilk_json_array_append(ratio_breakdown, ritem);

            if (!is_liab && tp && tp[0] && amt > 0.0) {
                int f = -1;
                for (int k = 0; k < agg_cnt; k++) {
                    if (strcmp(aggs[k].type, tp) == 0) {
                        f = k;
                        break;
                    }
                }
                if (f >= 0) {
                    aggs[f].sum += amt;
                } else if (agg_cnt < 32) {
                    snprintf(aggs[agg_cnt].type, sizeof(aggs[0].type), "%s", tp);
                    aggs[agg_cnt].sum = amt;
                    agg_cnt++;
                }
            }
        }
        csilk_json_free(breakdown);

        csilk_json_t* by_type = csilk_json_array();
        for (int k = 0; k < agg_cnt; k++) {
            csilk_json_t* to = csilk_json_object();
            csilk_json_add_string(to, "asset_type", aggs[k].type);
            csilk_json_add_number(
                to,
                "weight_pct",
                total_assets > 0.0 ? round((aggs[k].sum / total_assets) * 10000.0) / 100.0 : 0.0);
            csilk_json_array_append(by_type, to);
        }

        csilk_json_t* res = csilk_json_object();
        csilk_json_add_string(res, "privacy_mode", "ratio_only");
        csilk_json_add_number(
            res,
            "debt_ratio_pct",
            total_assets > 0.0 ? round((total_liabilities / total_assets) * 10000.0) / 100.0 : 0.0);
        csilk_json_add_number(
            res,
            "net_worth_ratio_pct",
            total_assets > 0.0 ? round((net_worth / total_assets) * 10000.0) / 100.0 : 0.0);
        csilk_json_add_array(res, "by_type_weights", by_type);
        csilk_json_add_array(res, "breakdown", ratio_breakdown);
        return ai_tool_json_serialize_free(res);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_number(res, "total_assets", total_assets);
    csilk_json_add_number(res, "total_liabilities", total_liabilities);
    csilk_json_add_number(res, "net_worth", net_worth);
    csilk_json_add_array(res, "breakdown", breakdown);

    size_t len = 0;
    char*  s = csilk_json_serialize(res, &len);
    csilk_json_free(res);
    return s;
}
