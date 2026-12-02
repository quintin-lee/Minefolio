#include "services/ai/tools/asset_tool.h"
#include "services/ai/tools/tool_spec.h"
#include "services/ai/tools/tool_helpers.h"
#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "common/db.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static char*
exec_propose_create_asset(const ai_tool_t*         tool,
                          const ai_tool_context_t* ctx,
                          const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    const char* name = args ? csilk_json_get_string(args, "name") : NULL;
    int64_t     cat_id_in = args ? db_get_int(args, "category_id") : 0;
    const char* cat_name_in = args ? csilk_json_get_string(args, "category_name") : NULL;
    int64_t     acct_id_in = args ? db_get_int(args, "account_id") : 0;
    const char* acct_name_in = args ? csilk_json_get_string(args, "account_name") : NULL;
    double      current_value = args ? db_get_num(args, "current_value") : 0.0;
    double      quantity = args ? db_get_num(args, "quantity") : 0.0;
    double      cost_basis = args ? db_get_num(args, "cost_basis") : 0.0;
    double      net_value = args ? db_get_num(args, "net_value") : 0.0;
    const char* currency = args ? csilk_json_get_string(args, "currency") : NULL;
    const char* symbol = args ? csilk_json_get_string(args, "symbol") : "";
    const char* note = args ? csilk_json_get_string(args, "note") : "";

    if (!name || !name[0]) {
        return ai_tool_json_error("资产名称不能为空", 1002);
    }
    if (current_value < 0.0 || quantity < 0.0 || cost_basis < 0.0 || net_value < 0.0) {
        return ai_tool_json_error("资产金额、份额、成本与净值不能为负数", 1002);
    }
    if (!currency || !currency[0]) {
        currency = "CNY";
    }

    int64_t ledger_id = ai_tool_resolve_ledger_id(ctx, args, true);

    /* 匹配资产分类 */
    int64_t       matched_cat_id = 0;
    char          matched_cat_name[128] = {0};
    csilk_json_t* cats = mf_ai_repo_category_list(ctx->pool, ctx->user_id, "asset");
    if (cats && csilk_json_is_array(cats)) {
        size_t n = csilk_json_array_size(cats);
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* c = csilk_json_array_get(cats, i);
            int64_t             cid = db_get_int(c, "id");
            const char*         cn = csilk_json_get_string(c, "name");
            if (cat_id_in > 0 && cid == cat_id_in) {
                matched_cat_id = cid;
                snprintf(matched_cat_name, sizeof(matched_cat_name), "%s", cn ? cn : "");
                break;
            }
            if (cat_id_in <= 0 && cat_name_in && cat_name_in[0] && cn &&
                ai_tool_str_icontains(cn, cat_name_in)) {
                matched_cat_id = cid;
                snprintf(matched_cat_name, sizeof(matched_cat_name), "%s", cn);
                break;
            }
            if (cat_id_in <= 0 && (!cat_name_in || !cat_name_in[0]) && i == 0) {
                matched_cat_id = cid;
                snprintf(matched_cat_name, sizeof(matched_cat_name), "%s", cn ? cn : "");
            }
        }
        csilk_json_free(cats);
    }
    if (matched_cat_id <= 0) {
        return ai_tool_json_error("未匹配到资产分类（type=asset），请先通过 get_categories(type='asset') 确认",
                                  1003);
    }

    /* 匹配可选所属账户容器 */
    int64_t matched_acct_id = acct_id_in > 0 ? acct_id_in : 0;
    char    matched_acct_name[128] = {0};
    if (acct_id_in > 0 || (acct_name_in && acct_name_in[0])) {
        csilk_json_t* accts = NULL;
        int64_t       atot = 0;
        if (account_usecase_query(ctx->pool, ctx->user_id, ledger_id, 0, &accts, &atot) == 0 &&
            accts && csilk_json_is_array(accts)) {
            for (size_t i = 0; i < csilk_json_array_size(accts); i++) {
                const csilk_json_t* a = csilk_json_array_get(accts, i);
                int64_t             aid = db_get_int(a, "id");
                const char*         an = csilk_json_get_string(a, "name");
                if ((acct_id_in > 0 && aid == acct_id_in) ||
                    (acct_name_in && acct_name_in[0] && an &&
                     ai_tool_str_icontains(an, acct_name_in))) {
                    matched_acct_id = aid;
                    snprintf(matched_acct_name, sizeof(matched_acct_name), "%s", an ? an : "");
                    break;
                }
            }
            csilk_json_free(accts);
        }
        if (!matched_acct_name[0]) {
            return ai_tool_json_error("未匹配到目标归属账户", 1003);
        }
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "ledger_id", (double)ledger_id);
    csilk_json_add_number(proposed_args, "category_id", (double)matched_cat_id);
    csilk_json_add_number(proposed_args, "account_id", (double)matched_acct_id);
    csilk_json_add_string(proposed_args, "name", name);
    csilk_json_add_number(proposed_args, "current_value", current_value);
    csilk_json_add_string(proposed_args, "currency", currency);
    csilk_json_add_number(proposed_args, "quantity", quantity);
    csilk_json_add_number(proposed_args, "cost_basis", cost_basis);
    csilk_json_add_number(proposed_args, "net_value", net_value);
    csilk_json_add_string(proposed_args, "symbol", symbol ? symbol : "");
    csilk_json_add_string(proposed_args, "note", note ? note : "");

    char val_buf[64];
    snprintf(val_buf, sizeof(val_buf), "%.2f %s", current_value, currency);
    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "资产名称", name, false);
    ai_tool_detail_add(details, "资产分类", matched_cat_name, false);
    ai_tool_detail_add(details, "初始估值", val_buf, true);
    if (matched_acct_name[0]) {
        ai_tool_detail_add(details, "归属账户", matched_acct_name, false);
    }
    if (symbol && symbol[0]) {
        ai_tool_detail_add(details, "标的代码", symbol, false);
    }

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "create");
    csilk_json_add_string(extra, "target_summary", name);
    csilk_json_add_string(extra, "category_name", matched_cat_name);
    csilk_json_add_string(extra, "account_name", matched_acct_name);
    csilk_json_add_array(extra, "target_details", details);

    ai_risk_level_t risk = (current_value >= 50000.0) ? AI_RISK_HIGH : AI_RISK_MEDIUM;
    char*           out = ai_tool_propose_finalize(
        ctx, "create_asset", "confirm_proposed_create_asset", risk, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_create_asset(const ai_tool_t*         tool,
                                   const ai_tool_context_t* ctx,
                                   const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_create_asset", args);
    if (verr) {
        return verr;
    }

    char               cv_buf[64], q_buf[64], cb_buf[64], uc_buf[64], nv_buf[64];
    create_asset_cmd_t cmd = {
        .user_id = ctx->user_id,
        .ledger_id = db_get_int(args, "ledger_id"),
        .category_id = db_get_int(args, "category_id"),
        .account_id = db_get_int(args, "account_id"),
        .name = csilk_json_get_string(args, "name"),
        .current_value = db_get_num(args, "current_value"),
        .current_value_str = db_get_decimal_str(args, "current_value", cv_buf, sizeof(cv_buf)),
        .currency = csilk_json_get_string(args, "currency"),
        .note = csilk_json_get_string(args, "note"),
        .quantity = db_get_num(args, "quantity"),
        .quantity_str = db_get_decimal_str(args, "quantity", q_buf, sizeof(q_buf)),
        .cost_basis = db_get_num(args, "cost_basis"),
        .cost_basis_str = db_get_decimal_str(args, "cost_basis", cb_buf, sizeof(cb_buf)),
        .unit_cost_str = db_get_decimal_str(args, "unit_cost", uc_buf, sizeof(uc_buf)),
        .net_value = db_get_num(args, "net_value"),
        .net_value_str = db_get_decimal_str(args, "net_value", nv_buf, sizeof(nv_buf)),
        .symbol = csilk_json_get_string(args, "symbol"),
    };
    asset_usecase_result_t ares = {0};
    if (asset_usecase_create(ctx->pool, &cmd, &ares) != 0 || ares.code != 0) {
        return ai_tool_json_error(ares.message[0] ? ares.message : "创建资产失败",
                                  ares.code ? ares.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)ares.id);
    csilk_json_add_string(res, "message", "资产已创建");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_update_asset(const ai_tool_t*         tool,
                          const ai_tool_context_t* ctx,
                          const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t asset_id = args ? db_get_int(args, "asset_id") : 0;
    if (asset_id <= 0 && args) {
        asset_id = db_get_int(args, "id");
    }
    if (asset_id <= 0) {
        return ai_tool_json_error("missing asset_id", 1002);
    }

    csilk_json_t* raw_arr = asset_get_raw((csilk_db_pool_t*)ctx->pool, ctx->user_id, asset_id);
    if (!raw_arr || csilk_json_array_size(raw_arr) == 0) {
        if (raw_arr) csilk_json_free(raw_arr);
        return ai_tool_json_error("资产不存在或无权限", 1003);
    }
    const csilk_json_t* cur = csilk_json_array_get(raw_arr, 0);
    char*               gerr = ai_tool_guard_record_access(
        ctx, args, db_get_int(cur, "ledger_id"), db_get_int(cur, "account_id"));
    if (gerr) {
        csilk_json_free(raw_arr);
        return gerr;
    }

    const char* cur_name = csilk_json_get_string(cur, "name") ? csilk_json_get_string(cur, "name") : "";
    double      cur_val = db_get_num(cur, "current_value");
    double      cur_qty = db_get_num(cur, "quantity");
    double      cur_cost = db_get_num(cur, "cost_basis");
    double      cur_net = db_get_num(cur, "net_value");
    const char* cur_sym = csilk_json_get_string(cur, "symbol") ? csilk_json_get_string(cur, "symbol") : "";
    const char* cur_cur =
        csilk_json_get_string(cur, "currency") ? csilk_json_get_string(cur, "currency") : "CNY";
    const char* cur_note = csilk_json_get_string(cur, "note") ? csilk_json_get_string(cur, "note") : "";

    const char* in_name = args ? csilk_json_get_string(args, "name") : NULL;
    const char* new_name = (in_name && in_name[0]) ? in_name : cur_name;
    const char* in_sym = args ? csilk_json_get_string(args, "symbol") : NULL;
    const char* new_sym = (args && csilk_json_get(args, "symbol")) ? (in_sym ? in_sym : "") : cur_sym;
    const char* in_cur = args ? csilk_json_get_string(args, "currency") : NULL;
    const char* new_cur = (in_cur && in_cur[0]) ? in_cur : cur_cur;
    const char* in_note = args ? csilk_json_get_string(args, "note") : NULL;
    const char* new_note = (args && csilk_json_get(args, "note")) ? (in_note ? in_note : "") : cur_note;

    bool   has_qty = (args && csilk_json_get(args, "quantity") != NULL);
    bool   has_cost = (args && csilk_json_get(args, "cost_basis") != NULL);
    bool   has_net = (args && csilk_json_get(args, "net_value") != NULL);
    bool   has_val = (args && csilk_json_get(args, "current_value") != NULL);
    double new_qty = has_qty ? db_get_num(args, "quantity") : cur_qty;
    double new_cost = has_cost ? db_get_num(args, "cost_basis") : cur_cost;
    double new_net = has_net ? db_get_num(args, "net_value") : cur_net;
    double new_val = has_val ? db_get_num(args, "current_value") : cur_val;

    csilk_json_t* diff = csilk_json_array();
    ai_tool_diff_add(diff, "name", "资产名称", cur_name, new_name, false);
    ai_tool_diff_add_num(diff, "current_value", "当前估值", cur_val, new_val, "", 2, true);
    if (has_qty) ai_tool_diff_add_num(diff, "quantity", "持有份额", cur_qty, new_qty, "", 4, false);
    if (has_cost) ai_tool_diff_add_num(diff, "cost_basis", "总成本", cur_cost, new_cost, "", 2, true);
    if (has_net) ai_tool_diff_add_num(diff, "net_value", "单位净值", cur_net, new_net, "", 4, true);
    ai_tool_diff_add(diff, "symbol", "代码", cur_sym, new_sym, false);
    ai_tool_diff_add(diff, "currency", "币种", cur_cur, new_cur, false);
    ai_tool_diff_add(diff, "note", "备注", cur_note, new_note, false);

    if (csilk_json_array_size(diff) == 0) {
        csilk_json_free(diff);
        csilk_json_free(raw_arr);
        return ai_tool_json_error("未检测到资产字段变更", 1002);
    }

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)asset_id);
    csilk_json_add_string(proposed_args, "name", new_name);
    if (has_val) {
        csilk_json_add_number(proposed_args, "current_value", new_val);
    }
    csilk_json_add_string(proposed_args, "currency", new_cur);
    csilk_json_add_string(proposed_args, "symbol", new_sym);
    csilk_json_add_string(proposed_args, "note", new_note);
    csilk_json_add_bool(proposed_args, "has_quantity", has_qty);
    csilk_json_add_number(proposed_args, "quantity", new_qty);
    csilk_json_add_bool(proposed_args, "has_cost_basis", has_cost);
    csilk_json_add_number(proposed_args, "cost_basis", new_cost);
    csilk_json_add_bool(proposed_args, "has_net_value", has_net);
    csilk_json_add_number(proposed_args, "net_value", new_net);

    char summary[160];
    snprintf(summary, sizeof(summary), "资产 #%lld · %s", (long long)asset_id, cur_name);
    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "update");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "diff", diff);

    csilk_json_free(raw_arr);

    ai_risk_level_t risk = (new_val >= 50000.0) ? AI_RISK_HIGH : AI_RISK_MEDIUM;
    char*           out = ai_tool_propose_finalize(
        ctx, "update_asset", "confirm_proposed_update_asset", risk, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_update_asset(const ai_tool_t*         tool,
                                   const ai_tool_context_t* ctx,
                                   const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_update_asset", args);
    if (verr) {
        return verr;
    }

    int64_t asset_id = db_get_int(args, "id");
    char*   gerr = ai_tool_guard_asset_access(ctx, args, 0, asset_id);
    if (gerr) {
        return gerr;
    }

    bool               has_val = (args && csilk_json_get(args, "current_value") != NULL);
    char               cv_buf[64] = {0}, q_buf[64], cb_buf[64], uc_buf[64], nv_buf[64];
    update_asset_cmd_t cmd = {
        .user_id = ctx->user_id,
        .id = db_get_int(args, "id"),
        .name = csilk_json_get_string(args, "name"),
        .current_value = has_val ? db_get_num(args, "current_value") : 0.0,
        .current_value_str =
            has_val ? db_get_decimal_str(args, "current_value", cv_buf, sizeof(cv_buf)) : NULL,
        .currency = csilk_json_get_string(args, "currency"),
        .symbol = csilk_json_get_string(args, "symbol"),
        .note = csilk_json_get_string(args, "note"),
        .has_quantity = csilk_json_get_bool(args, "has_quantity"),
        .quantity = db_get_num(args, "quantity"),
        .quantity_str = db_get_decimal_str(args, "quantity", q_buf, sizeof(q_buf)),
        .has_cost_basis = csilk_json_get_bool(args, "has_cost_basis"),
        .cost_basis = db_get_num(args, "cost_basis"),
        .cost_basis_str = db_get_decimal_str(args, "cost_basis", cb_buf, sizeof(cb_buf)),
        .unit_cost_str = db_get_decimal_str(args, "unit_cost", uc_buf, sizeof(uc_buf)),
        .has_net_value = csilk_json_get_bool(args, "has_net_value"),
        .net_value = db_get_num(args, "net_value"),
        .net_value_str = db_get_decimal_str(args, "net_value", nv_buf, sizeof(nv_buf)),
    };
    asset_usecase_result_t ares = {0};
    if (asset_usecase_update(ctx->pool, &cmd, &ares) != 0 || ares.code != 0) {
        return ai_tool_json_error(ares.message[0] ? ares.message : "更新资产失败",
                                  ares.code ? ares.code : 1002);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)cmd.id);
    csilk_json_add_string(res, "message", "资产属性与持仓估值已更新");
    return ai_tool_json_serialize_free(res);
}

static char*
exec_propose_delete_asset(const ai_tool_t*         tool,
                          const ai_tool_context_t* ctx,
                          const csilk_json_t*      args)
{
    (void)tool;
    if (!ai_tool_ctx_valid(ctx)) {
        return ai_tool_json_error("invalid context", 0);
    }

    int64_t asset_id = args ? db_get_int(args, "asset_id") : 0;
    if (asset_id <= 0 && args) {
        asset_id = db_get_int(args, "id");
    }
    if (asset_id <= 0) {
        return ai_tool_json_error("missing asset_id", 1002);
    }

    csilk_json_t* raw_arr = asset_get_raw((csilk_db_pool_t*)ctx->pool, ctx->user_id, asset_id);
    if (!raw_arr || csilk_json_array_size(raw_arr) == 0) {
        if (raw_arr) csilk_json_free(raw_arr);
        return ai_tool_json_error("资产不存在或无权限", 1003);
    }
    const csilk_json_t* cur = csilk_json_array_get(raw_arr, 0);
    char*               gerr = ai_tool_guard_record_access(
        ctx, args, db_get_int(cur, "ledger_id"), db_get_int(cur, "account_id"));
    if (gerr) {
        csilk_json_free(raw_arr);
        return gerr;
    }
    const char* cur_name = csilk_json_get_string(cur, "name") ? csilk_json_get_string(cur, "name") : "";
    const char* cur_cur =
        csilk_json_get_string(cur, "currency") ? csilk_json_get_string(cur, "currency") : "CNY";
    double cur_val = db_get_num(cur, "current_value");

    csilk_json_t* proposed_args = csilk_json_object();
    csilk_json_add_number(proposed_args, "id", (double)asset_id);

    char val_buf[64], summary[160];
    snprintf(val_buf, sizeof(val_buf), "%.2f %s", cur_val, cur_cur);
    snprintf(summary, sizeof(summary), "删除资产 #%lld · %s", (long long)asset_id, cur_name);

    csilk_json_t* details = csilk_json_array();
    ai_tool_detail_add(details, "资产名称", cur_name, false);
    ai_tool_detail_add(details, "当前估值", val_buf, true);

    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_string(extra, "operation", "delete");
    csilk_json_add_string(extra, "risk_level", "high");
    csilk_json_add_string(
        extra, "danger_warning", "删除资产将移除该标的及其关联记录，且不可撤销");
    csilk_json_add_string(extra, "target_summary", summary);
    csilk_json_add_array(extra, "target_details", details);

    csilk_json_free(raw_arr);

    char* out = ai_tool_propose_finalize(
        ctx, "delete_asset", "confirm_proposed_delete_asset", AI_RISK_HIGH, proposed_args, extra);
    csilk_json_free(proposed_args);
    csilk_json_free(extra);
    return out;
}

static char*
exec_confirm_proposed_delete_asset(const ai_tool_t*         tool,
                                   const ai_tool_context_t* ctx,
                                   const csilk_json_t*      args)
{
    (void)tool;
    char* verr = ai_tool_confirm_verify(ctx, "confirm_proposed_delete_asset", args);
    if (verr) {
        return verr;
    }

    int64_t asset_id = db_get_int(args, "id");
    char*   gerr = ai_tool_guard_asset_access(ctx, args, 0, asset_id);
    if (gerr) {
        return gerr;
    }

    delete_asset_cmd_t cmd = {
        .user_id = ctx->user_id,
        .id = asset_id,
    };
    asset_usecase_result_t ares = {0};
    if (asset_usecase_delete(ctx->pool, &cmd, &ares) != 0 || ares.code != 0) {
        return ai_tool_json_error(ares.message[0] ? ares.message : "删除资产失败",
                                  ares.code ? ares.code : 1004);
    }

    csilk_json_t* res = csilk_json_object();
    csilk_json_add_bool(res, "success", true);
    csilk_json_add_number(res, "id", (double)cmd.id);
    csilk_json_add_string(res, "message", "资产已删除");
    return ai_tool_json_serialize_free(res);
}

static const ai_tool_spec_t s_asset_tool_specs[] = {
    {
        .name = "get_assets",
        .description = "查询当前用户的资产与负债账户列表，支持按资产类型和分页筛选",
        .permission = AI_PERM_READ,
        .risk = AI_RISK_LOW,
        .execute = exec_get_assets,
        .param_count = 4,
        .params = {
            AI_TOOL_PARAM("asset_type",
                          "string",
                          "可选资产分类筛选：cash, bank, stock, fund, crypto, loan, credit_card"),
            AI_TOOL_PARAM("page", "integer", "当前页码，默认 1"),
            AI_TOOL_PARAM("page_size", "integer", "每页条数，默认 20"),
            AI_TOOL_PARAM("account_id", "integer", "可选账户 ID 筛选"),
        },
    },
    {
        .name = "get_asset_detail",
        .description = "查询指定资产的完整详情、持仓成本与近期净值/价格变动历史",
        .permission = AI_PERM_READ,
        .risk = AI_RISK_LOW,
        .execute = exec_get_asset_detail,
        .param_count = 1,
        .params = {
            AI_TOOL_PARAM_REQ("asset_id", "integer", "要查询详情的资产 ID"),
        },
    },
    {
        .name = "get_asset_breakdown",
        .description = "获取用户的资产配置分布、负债构成与总净资产测算",
        .permission = AI_PERM_READ,
        .risk = AI_RISK_LOW,
        .execute = exec_get_asset_breakdown,
    },
    {
        .name = "propose_create_asset",
        .description = "拟新增资产或负债账户，生成确认草案；须输出 ```action 卡片（action_type: create_asset）由用户确认后创建",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_MEDIUM,
        .is_mutation = true,
        .requires_id = true,
        .execute = exec_propose_create_asset,
        .param_count = 11,
        .params = {
            AI_TOOL_PARAM_REQ("name", "string", "资产名称（如 招商银行储蓄卡、沪深300ETF）"),
            AI_TOOL_PARAM("category_id", "integer", "资产分类 ID"),
            AI_TOOL_PARAM("category_name", "string", "资产分类名称（如 现金、银行卡、股票、基金、信用卡）"),
            AI_TOOL_PARAM("account_id", "integer", "可选归属账户容器 ID"),
            AI_TOOL_PARAM("account_name", "string", "可选归属账户名称"),
            AI_TOOL_PARAM("current_value", "number", "当前余额或估值，默认 0"),
            AI_TOOL_PARAM("currency", "string", "币种，默认 CNY"),
            AI_TOOL_PARAM("quantity", "number", "可选初始持仓份额"),
            AI_TOOL_PARAM("cost_basis", "number", "可选持仓成本"),
            AI_TOOL_PARAM("net_value", "number", "可选单位净值"),
            AI_TOOL_PARAM("symbol", "string", "可选行情代码"),
        },
    },
    {
        .name = "confirm_proposed_create_asset",
        .description = "用户确认创建资产",
        .action_type = "create_asset",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .internal_only = true,
        .execute = exec_confirm_proposed_create_asset,
        .param_count = 12,
        .params = {
            AI_TOOL_PARAM("ledger_id", "integer", "账本 ID"),
            AI_TOOL_PARAM_REQ("category_id", "integer", "资产分类 ID"),
            AI_TOOL_PARAM("account_id", "integer", "归属账户 ID"),
            AI_TOOL_PARAM_REQ("name", "string", "资产名称"),
            AI_TOOL_PARAM("current_value", "number", "当前估值"),
            AI_TOOL_PARAM("currency", "string", "币种"),
            AI_TOOL_PARAM("quantity", "number", "份额"),
            AI_TOOL_PARAM("cost_basis", "number", "成本"),
            AI_TOOL_PARAM("net_value", "number", "净值"),
            AI_TOOL_PARAM("symbol", "string", "代码"),
            AI_TOOL_PARAM("note", "string", "备注"),
            AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
        },
    },
    {
        .name = "propose_update_asset",
        .description = "拟修改指定资产名称、估值、持仓份额/净值或备注，生成字段 Diff 确认卡片（action_type: update_asset）",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_MEDIUM,
        .is_mutation = true,
        .requires_id = true,
        .execute = exec_propose_update_asset,
        .param_count = 9,
        .params = {
            AI_TOOL_PARAM_REQ("asset_id", "integer", "待修改资产 ID"),
            AI_TOOL_PARAM("name", "string", "新资产名称"),
            AI_TOOL_PARAM("current_value", "number", "新当前余额/估值"),
            AI_TOOL_PARAM("quantity", "number", "新持仓份额"),
            AI_TOOL_PARAM("cost_basis", "number", "新成本基础"),
            AI_TOOL_PARAM("net_value", "number", "新单位净值"),
            AI_TOOL_PARAM("symbol", "string", "新标的代码"),
            AI_TOOL_PARAM("currency", "string", "新币种"),
            AI_TOOL_PARAM("note", "string", "新备注"),
        },
    },
    {
        .name = "confirm_proposed_update_asset",
        .description = "用户确认更新资产属性或持仓估值",
        .action_type = "update_asset",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .internal_only = true,
        .execute = exec_confirm_proposed_update_asset,
        .param_count = 13,
        .params = {
            AI_TOOL_PARAM_REQ("id", "integer", "资产 ID"),
            AI_TOOL_PARAM("name", "string", "名称"),
            AI_TOOL_PARAM("current_value", "number", "估值"),
            AI_TOOL_PARAM("currency", "string", "币种"),
            AI_TOOL_PARAM("symbol", "string", "代码"),
            AI_TOOL_PARAM("note", "string", "备注"),
            AI_TOOL_PARAM("has_quantity", "boolean", "更新份额标记"),
            AI_TOOL_PARAM("quantity", "number", "份额"),
            AI_TOOL_PARAM("has_cost_basis", "boolean", "更新成本标记"),
            AI_TOOL_PARAM("cost_basis", "number", "成本"),
            AI_TOOL_PARAM("has_net_value", "boolean", "更新净值标记"),
            AI_TOOL_PARAM("net_value", "number", "净值"),
            AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
        },
    },
    {
        .name = "propose_delete_asset",
        .description = "拟删除指定资产账户，生成高危确认卡片（action_type: delete_asset）",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .execute = exec_propose_delete_asset,
        .param_count = 1,
        .params = {
            AI_TOOL_PARAM_REQ("asset_id", "integer", "待删除资产 ID"),
        },
    },
    {
        .name = "confirm_proposed_delete_asset",
        .description = "用户确认删除资产",
        .action_type = "delete_asset",
        .permission = AI_PERM_WRITE,
        .risk = AI_RISK_HIGH,
        .is_mutation = true,
        .requires_id = true,
        .internal_only = true,
        .execute = exec_confirm_proposed_delete_asset,
        .param_count = 2,
        .params = {
            AI_TOOL_PARAM_REQ("id", "integer", "资产 ID"),
            AI_TOOL_PARAM_REQ("draft_token", "string", "防伪确认令牌"),
        },
    },
};

void
ai_tool_asset_register_all(void)
{
    ai_tool_register_specs(s_asset_tool_specs,
                           sizeof(s_asset_tool_specs) / sizeof(s_asset_tool_specs[0]));
}
