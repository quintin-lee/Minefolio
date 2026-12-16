#include "application/import_export/holding_import_usecases.h"
#include "application/account/dtos.h"
#include "application/account/usecases.h"
#include "application/task/async_task_manager.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/financial/decimal.h"
#include "core/financial/price.h"
#include "domain/asset/rules.h"
#include "domain/holding_import/rules.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/category_repo_impl.h"
#include "services/ai/model/vision.h"
#include "services/ai/model/vision_structured.h"
#include "services/market/quote_engine.h"
#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define MF_HOLDING_SCAN_MAX_ITEMS 128

static atomic_uint_fast64_t g_holding_batch_seq = 0;

typedef struct {
    int64_t account_id;
    char*   platform_hint;
    char*   model_override;
    char*   provider_override;
    char**  images;
    size_t  image_count;
} holding_scan_task_arg_t;

static void
holding_scan_task_cleanup(void* raw)
{
    holding_scan_task_arg_t* arg = (holding_scan_task_arg_t*)raw;
    if (!arg) {
        return;
    }
    if (arg->images) {
        for (size_t i = 0; i < arg->image_count; i++) {
            if (arg->images[i]) {
                explicit_bzero(arg->images[i], strlen(arg->images[i]));
                free(arg->images[i]);
            }
        }
        free(arg->images);
    }
    free(arg->platform_hint);
    free(arg->model_override);
    free(arg->provider_override);
    free(arg);
}

static void
safe_copy_str(char* dst, size_t cap, const char* src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

static void
json_read_scalar_str(const csilk_json_t* obj, const char* key, char* out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!obj || !key) {
        return;
    }
    char        buf[64] = {0};
    const char* res = db_get_decimal_str(obj, key, buf, sizeof(buf));
    if (res && res[0]) {
        safe_copy_str(out, cap, res);
    }
}

static void
infer_asset_type(const char* hint, const char* raw_name, const char* raw_symbol, char* out, size_t cap)
{
    if (hint && hint[0]) {
        if (strcmp(hint, "fund") == 0 || strcmp(hint, "stock") == 0 || strcmp(hint, "bond") == 0 ||
            strcmp(hint, "crypto") == 0 || strcmp(hint, "cash") == 0 ||
            strcmp(hint, "other_asset") == 0) {
            safe_copy_str(out, cap, hint);
            return;
        }
    }
    if (raw_name &&
        (strstr(raw_name, "余额宝") || strstr(raw_name, "零钱通") || strstr(raw_name, "活期") ||
         strstr(raw_name, "存款") || strstr(raw_name, "现金"))) {
        safe_copy_str(out, cap, "cash");
        return;
    }
    if (raw_name && (strstr(raw_name, "理财") || strstr(raw_name, "稳健") || strstr(raw_name, "月月"))) {
        safe_copy_str(out, cap, "other_asset");
        return;
    }
    if (raw_symbol && raw_symbol[0]) {
        size_t len = strlen(raw_symbol);
        if (len == 6 && (raw_symbol[0] == '6' || raw_symbol[0] == '3' ||
                         (raw_symbol[0] == '0' && raw_symbol[1] == '0' &&
                          (raw_symbol[2] == '0' || raw_symbol[2] == '2')))) {
            safe_copy_str(out, cap, "stock");
            return;
        }
    }
    safe_copy_str(out, cap, "fund");
}

static int64_t
pick_default_category_id(const mf_category_t* cats, size_t cat_count, const char* asset_type)
{
    if (!cats || cat_count == 0) {
        return 0;
    }
    int64_t fallback = 0;
    for (size_t i = 0; i < cat_count; i++) {
        if (strcmp(cats[i].type, "asset") != 0) {
            continue;
        }
        if (fallback == 0) {
            fallback = cats[i].id;
        }
        if (asset_type && asset_type[0] && strcmp(cats[i].asset_type, asset_type) == 0) {
            return cats[i].id;
        }
    }
    return fallback;
}

static int
cmp_candidate_desc(const void* a, const void* b)
{
    const mf_holding_candidate_t* ca = (const mf_holding_candidate_t*)a;
    const mf_holding_candidate_t* cb = (const mf_holding_candidate_t*)b;
    return cb->score - ca->score;
}

static const csilk_json_t*
find_matching_asset(const csilk_json_t* assets_arr, const char* symbol, const char* raw_name)
{
    if (!assets_arr || !csilk_json_is_array(assets_arr)) {
        return NULL;
    }
    size_t n = csilk_json_array_size(assets_arr);
    if (symbol && symbol[0]) {
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* a = csilk_json_array_get(assets_arr, i);
            const char*         asym = csilk_json_get_string(a, "symbol");
            if (asym && asym[0] && strcasecmp(asym, symbol) == 0) {
                return a;
            }
        }
    }
    char norm_raw[128];
    mf_holding_import_normalize_name(raw_name, norm_raw, sizeof(norm_raw));
    if (norm_raw[0]) {
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* a = csilk_json_array_get(assets_arr, i);
            const char*         aname = csilk_json_get_string(a, "name");
            char                norm_a[128];
            mf_holding_import_normalize_name(aname, norm_a, sizeof(norm_a));
            if (norm_a[0] && strcmp(norm_a, norm_raw) == 0) {
                return a;
            }
        }
    }
    return NULL;
}

static void
format_today_ymd(char out[16])
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(out, 16, "%Y-%m-%d", &tm_now);
}

static int
holding_scan_task_fn(void*   raw_pool,
                     int64_t task_id,
                     int64_t user_id,
                     int64_t ledger_id,
                     void*   raw_arg,
                     char**  out_result_json,
                     char*   err_buf,
                     size_t  err_cap)
{
    csilk_db_pool_t*         pool = (csilk_db_pool_t*)raw_pool;
    holding_scan_task_arg_t* targ = (holding_scan_task_arg_t*)raw_arg;
    if (!targ || !targ->images || targ->image_count == 0) {
        snprintf(err_buf, err_cap, "未提供持仓截图");
        return -1;
    }

    mf_async_task_update_progress(pool, task_id, 15, "正在调用多模态模型识别持仓截图");

    static const char kHoldingPrompt[] =
        "你是个人财务持仓截图识别助手。用户上传了来自支付宝/天天基金/东方财富/微信理财通/银行App的"
        "持仓截图（共1~5张，可能存在滚动重叠）。请忠实抽取每条可见持仓，严禁编造看不清或不存在的代码或份额，"
        "所有数字必须使用十进制字符串（不含货币符号和千分位逗号）。只输出标准 JSON（不要 markdown 代码块）：\n"
        "{\n"
        "  \"detected_platform\": \"alipay|tiantian|eastmoney|wechat|bank|unknown\",\n"
        "  \"snapshot_date\": \"YYYY-MM-DD（看不出则为空）\",\n"
        "  \"currency_default\": \"CNY\",\n"
        "  \"items\": [\n"
        "    {\n"
        "      \"raw_name\": \"标的全称或截图显示名称\",\n"
        "      \"raw_symbol\": \"6位基金/股票代码，未显示则留空\",\n"
        "      \"asset_type_hint\": \"fund|stock|bond|crypto|cash|other_asset\",\n"
        "      \"currency\": \"CNY\",\n"
        "      \"market_value\": \"持有金额/市值字符串\",\n"
        "      \"quantity\": \"持有份额/股数，未显示则留空\",\n"
        "      \"unit_cost\": \"持仓成本单价，未显示则留空\",\n"
        "      \"cost_basis\": \"总成本，未显示则留空\",\n"
        "      \"holding_pnl\": \"持有收益额（可为负），未显示则留空\",\n"
        "      \"holding_pnl_pct\": \"持有收益率百分比数字如14.37，未显示则留空\",\n"
        "      \"current_price\": \"现价/净值，未显示则留空\",\n"
        "      \"confidence\": 0.92,\n"
        "      \"source_image_index\": 0\n"
        "    }\n"
        "  ]\n"
        "}";

    char prompt_buf[2048];
    if (targ->platform_hint && targ->platform_hint[0] &&
        strcmp(targ->platform_hint, "auto") != 0) {
        snprintf(prompt_buf,
                 sizeof(prompt_buf),
                 "%s\n\n用户提示平台来源：%s",
                 kHoldingPrompt,
                 targ->platform_hint);
    } else {
        snprintf(prompt_buf, sizeof(prompt_buf), "%s", kHoldingPrompt);
    }

    ai_vision_structured_req_t vreq = {
        .image_urls = (const char* const*)targ->images,
        .image_count = targ->image_count,
        .prompt = prompt_buf,
        .model_override = targ->model_override,
        .provider_override = targ->provider_override,
        .max_tokens = 4096,
        .temperature = 0.1,
        .timeout_sec = 90,
    };

    char* raw_text = NULL;
    if (ai_vision_call_structured(&vreq, &raw_text, err_buf, err_cap) != 0) {
        return -1;
    }

    mf_async_task_update_progress(pool, task_id, 45, "正在解析并合并跨图持仓");

    char*         json_block = ai_vision_extract_json_block(raw_text);
    free(raw_text);
    csilk_json_t* parsed = json_block ? csilk_json_parse(json_block) : NULL;
    free(json_block);
    if (!parsed || !csilk_json_is_object(parsed)) {
        if (parsed) {
            csilk_json_free(parsed);
        }
        snprintf(err_buf, err_cap, "未能从视觉识别结果解析有效 JSON");
        return -1;
    }

    const char* platform = csilk_json_get_string(parsed, "detected_platform");
    if (!platform || !platform[0]) {
        platform = (targ->platform_hint && targ->platform_hint[0]) ? targ->platform_hint : "unknown";
    }
    const char* snap_date = csilk_json_get_string(parsed, "snapshot_date");
    char        today_buf[16];
    format_today_ymd(today_buf);
    const char* eff_snap_date =
        (snap_date && strlen(snap_date) == 10) ? snap_date : today_buf;
    const char* def_cur = csilk_json_get_string(parsed, "currency_default");
    if (!def_cur || !def_cur[0]) {
        def_cur = "CNY";
    }

    const csilk_json_t* raw_items_arr = csilk_json_get(parsed, "items");
    size_t              raw_cnt =
        (raw_items_arr && csilk_json_is_array(raw_items_arr)) ? csilk_json_array_size(raw_items_arr) : 0;
    if (raw_cnt > MF_HOLDING_SCAN_MAX_ITEMS) {
        raw_cnt = MF_HOLDING_SCAN_MAX_ITEMS;
    }

    mf_holding_raw_item_t* raw_items =
        raw_cnt > 0 ? calloc(raw_cnt, sizeof(mf_holding_raw_item_t)) : NULL;
    if (raw_cnt > 0 && !raw_items) {
        csilk_json_free(parsed);
        snprintf(err_buf, err_cap, "内存不足");
        return -1;
    }

    for (size_t i = 0; i < raw_cnt; i++) {
        const csilk_json_t* it = csilk_json_array_get(raw_items_arr, i);
        mf_holding_raw_item_t* dst = &raw_items[i];
        safe_copy_str(dst->raw_name, sizeof(dst->raw_name), csilk_json_get_string(it, "raw_name"));
        safe_copy_str(
            dst->raw_symbol, sizeof(dst->raw_symbol), csilk_json_get_string(it, "raw_symbol"));
        safe_copy_str(dst->asset_type_hint,
                      sizeof(dst->asset_type_hint),
                      csilk_json_get_string(it, "asset_type_hint"));
        const char* cur_s = csilk_json_get_string(it, "currency");
        safe_copy_str(dst->currency, sizeof(dst->currency), (cur_s && cur_s[0]) ? cur_s : def_cur);
        json_read_scalar_str(it, "market_value", dst->market_value_str, sizeof(dst->market_value_str));
        json_read_scalar_str(it, "quantity", dst->quantity_str, sizeof(dst->quantity_str));
        json_read_scalar_str(it, "unit_cost", dst->unit_cost_str, sizeof(dst->unit_cost_str));
        json_read_scalar_str(it, "cost_basis", dst->cost_basis_str, sizeof(dst->cost_basis_str));
        json_read_scalar_str(it, "holding_pnl", dst->holding_pnl_str, sizeof(dst->holding_pnl_str));
        json_read_scalar_str(
            it, "holding_pnl_pct", dst->holding_pnl_pct_str, sizeof(dst->holding_pnl_pct_str));
        json_read_scalar_str(
            it, "current_price", dst->current_price_str, sizeof(dst->current_price_str));
        dst->confidence = db_get_num(it, "confidence");
        if (dst->confidence <= 0.0) {
            dst->confidence = 0.85;
        }
        dst->source_image_index = (int)db_get_int(it, "source_image_index");
    }

    size_t dedup_cnt = mf_holding_import_dedup_items(raw_items, raw_cnt);
    size_t merged_count = raw_cnt - dedup_cnt;

    mf_async_task_update_progress(pool, task_id, 65, "正在匹配代码、拉取最新净值并对比存量持仓");

    int64_t       acct_total = 0;
    csilk_json_t* acct_assets =
        asset_list(pool, user_id, user_id, ledger_id, 1, 500, NULL, targ->account_id, &acct_total);

    mf_category_t* cats = NULL;
    size_t         cat_cnt = 0;
    mf_category_repo_list(pool, user_id, ledger_id, "asset", &cats, &cat_cnt);

    csilk_json_t* res = csilk_json_object();
    uint64_t      seq = atomic_fetch_add(&g_holding_batch_seq, 1) + 1;
    char          batch_id[64];
    snprintf(batch_id,
             sizeof(batch_id),
             "hs_%lld_%d_%llu",
             (long long)time(NULL),
             (int)getpid(),
             (unsigned long long)seq);

    csilk_json_add_string(res, "batch_id", batch_id);
    csilk_json_add_string(res, "detected_platform", platform);
    csilk_json_add_string(res, "snapshot_date", eff_snap_date);
    csilk_json_add_int(res, "account_id", targ->account_id);

    csilk_json_t* warnings = csilk_json_array();
    if (merged_count > 0) {
        char wbuf[96];
        snprintf(wbuf, sizeof(wbuf), "已自动合并 %zu 条跨图重复持仓", merged_count);
        csilk_json_array_append(warnings, csilk_json_string_new(wbuf));
    }

    csilk_json_t* out_items = csilk_json_array();

    for (size_t i = 0; i < dedup_cnt; i++) {
        const mf_holding_raw_item_t* raw = &raw_items[i];
        char                         asset_type[32];
        infer_asset_type(
            raw->asset_type_hint, raw->raw_name, raw->raw_symbol, asset_type, sizeof(asset_type));
        bool is_inv = mf_asset_is_investment_type_str(asset_type);

        char best_symbol[32] = {0};
        char best_source[32] = {0};
        char latest_nav_str[64] = {0};
        char nav_date[16] = {0};
        bool needs_symbol_confirm = false;

        mf_holding_candidate_t top_cands[8];
        int                    cand_cnt = 0;

        safe_copy_str(best_symbol, sizeof(best_symbol), raw->raw_symbol);

        if (is_inv) {
            char norm_name[128];
            mf_holding_import_normalize_name(raw->raw_name, norm_name, sizeof(norm_name));
            const char* kw = raw->raw_symbol[0] ? raw->raw_symbol : norm_name;
            if (kw && kw[0]) {
                market_search_item_t sres[8];
                int                  scnt = quote_engine_search(kw, sres, 8);
                for (int j = 0; j < scnt && j < 8; j++) {
                    bool nc = false;
                    int  sc = mf_holding_import_score_candidate(raw->raw_name,
                                                               raw->raw_symbol,
                                                               sres[j].name,
                                                               sres[j].symbol,
                                                               sres[j].source,
                                                               &nc);
                    if (sc <= 0 && !raw->raw_symbol[0]) {
                        continue;
                    }
                    safe_copy_str(top_cands[cand_cnt].symbol,
                                  sizeof(top_cands[cand_cnt].symbol),
                                  sres[j].symbol);
                    safe_copy_str(
                        top_cands[cand_cnt].name, sizeof(top_cands[cand_cnt].name), sres[j].name);
                    safe_copy_str(top_cands[cand_cnt].source,
                                  sizeof(top_cands[cand_cnt].source),
                                  sres[j].source);
                    top_cands[cand_cnt].score = sc;
                    cand_cnt++;
                }
                if (cand_cnt > 1) {
                    qsort(top_cands, (size_t)cand_cnt, sizeof(top_cands[0]), cmp_candidate_desc);
                }
                if (cand_cnt > 0 && top_cands[0].score > 0) {
                    safe_copy_str(best_symbol, sizeof(best_symbol), top_cands[0].symbol);
                    safe_copy_str(best_source, sizeof(best_source), top_cands[0].source);
                    mf_holding_import_score_candidate(raw->raw_name,
                                                      raw->raw_symbol,
                                                      top_cands[0].name,
                                                      top_cands[0].symbol,
                                                      top_cands[0].source,
                                                      &needs_symbol_confirm);
                }
            }

            if (best_symbol[0]) {
                market_quote_t q;
                memset(&q, 0, sizeof(q));
                if (quote_engine_fetch_quote(
                        best_symbol, best_source[0] ? best_source : NULL, &q) == 0 &&
                    q.current_price > 0.0) {
                    price_t np;
                    if (price_from_double(q.current_price, 6, currency_from_str(raw->currency), &np) ==
                        DECIMAL_OK) {
                        price_to_string_fixed(np, 4, latest_nav_str, sizeof(latest_nav_str));
                    }
                    if (q.nav_date[0]) {
                        safe_copy_str(nav_date, sizeof(nav_date), q.nav_date);
                    } else if (strlen(q.quote_time) >= 10) {
                        snprintf(nav_date, sizeof(nav_date), "%.10s", q.quote_time);
                    }
                    if (!best_source[0] && q.source[0]) {
                        safe_copy_str(best_source, sizeof(best_source), q.source);
                    }
                }
            }
        }

        mf_holding_derived_t derived;
        mf_holding_import_derive_and_verify(raw, latest_nav_str, is_inv, &derived);

        const csilk_json_t* matched =
            find_matching_asset(acct_assets, best_symbol, raw->raw_name);
        mf_holding_existing_t  ex_info;
        mf_holding_existing_t* ex_ptr = NULL;
        int64_t                matched_asset_id = 0;
        const char*            matched_asset_name = "";
        int64_t                category_id =
            pick_default_category_id(cats, cat_cnt, asset_type);

        if (matched) {
            memset(&ex_info, 0, sizeof(ex_info));
            ex_info.asset_id = db_get_int(matched, "id");
            matched_asset_id = ex_info.asset_id;
            matched_asset_name = csilk_json_get_string(matched, "name")
                                     ? csilk_json_get_string(matched, "name")
                                     : "";
            safe_copy_str(ex_info.name, sizeof(ex_info.name), matched_asset_name);
            safe_copy_str(ex_info.symbol,
                          sizeof(ex_info.symbol),
                          csilk_json_get_string(matched, "symbol"));
            safe_copy_str(ex_info.asset_type,
                          sizeof(ex_info.asset_type),
                          csilk_json_get_string(matched, "asset_type"));
            ex_info.quantity = db_get_decimal(matched, "quantity");
            ex_info.cost_basis = db_get_decimal(matched, "cost_basis");
            ex_info.net_value = db_get_decimal(matched, "net_value");
            ex_info.current_value = db_get_decimal(matched, "current_value");
            ex_info.tx_count = asset_count_transactions(pool, user_id, ex_info.asset_id);
            int64_t existing_cid = db_get_int(matched, "category_id");
            if (existing_cid > 0) {
                category_id = existing_cid;
            }
            ex_ptr = &ex_info;
        }

        mf_holding_diff_t diff;
        mf_holding_import_compute_diff(&derived, ex_ptr, is_inv, &diff);

        char t_qty[64], t_cost[64], t_mv[64], t_nav[64], err_pct_s[64];
        char c_qty[64] = "0.0000", c_cost[64] = "0.00", d_qty[64], d_cost[64];
        decimal_to_string_fixed(derived.quantity, 4, t_qty, sizeof(t_qty));
        decimal_to_string_fixed(derived.cost_basis, 2, t_cost, sizeof(t_cost));
        decimal_to_string_fixed(derived.market_value, 2, t_mv, sizeof(t_mv));
        decimal_to_string_fixed(derived.latest_nav, 4, t_nav, sizeof(t_nav));
        decimal_to_string_fixed(derived.verify_error_pct, 2, err_pct_s, sizeof(err_pct_s));
        decimal_to_string_fixed(diff.delta_quantity, 4, d_qty, sizeof(d_qty));
        decimal_to_string_fixed(diff.delta_cost_basis, 2, d_cost, sizeof(d_cost));
        if (ex_ptr) {
            decimal_to_string_fixed(ex_info.quantity, 4, c_qty, sizeof(c_qty));
            decimal_to_string_fixed(ex_info.cost_basis, 2, c_cost, sizeof(c_cost));
        }

        csilk_json_t* item_obj = csilk_json_object();
        csilk_json_add_int(item_obj, "index", (int64_t)i);
        csilk_json_add_string(item_obj, "raw_name", raw->raw_name);
        csilk_json_add_int(item_obj, "matched_asset_id", matched_asset_id);
        csilk_json_add_string(item_obj, "matched_asset_name", matched_asset_name);
        csilk_json_add_int(item_obj, "category_id", category_id);
        csilk_json_add_string(item_obj, "symbol", best_symbol);
        csilk_json_add_string(item_obj, "quote_source", best_source);
        csilk_json_add_string(item_obj, "asset_type", asset_type);
        csilk_json_add_string(item_obj, "currency", raw->currency);
        csilk_json_add_string(item_obj, "latest_nav", t_nav);
        csilk_json_add_string(item_obj, "nav_date", nav_date);
        csilk_json_add_string(item_obj, "target_quantity", t_qty);
        csilk_json_add_string(item_obj, "target_cost_basis", t_cost);
        csilk_json_add_string(item_obj, "target_market_value", t_mv);
        csilk_json_add_string(item_obj, "current_quantity", c_qty);
        csilk_json_add_string(item_obj, "current_cost_basis", c_cost);
        csilk_json_add_string(item_obj, "delta_quantity", d_qty);
        csilk_json_add_string(item_obj, "delta_cost_basis", d_cost);
        csilk_json_add_string(item_obj, "action", mf_holding_action_str(diff.action));
        csilk_json_add_string(
            item_obj, "verify_status", mf_holding_verify_status_str(derived.verify_status));
        csilk_json_add_string(item_obj, "verify_error_pct", err_pct_s);
        csilk_json_add_bool(item_obj, "selected",
                            derived.default_selected && diff.action != MF_HOLDING_ACT_UNCHANGED);
        csilk_json_add_bool(item_obj, "needs_symbol_confirm", needs_symbol_confirm);
        csilk_json_add_bool(item_obj, "cost_fallback_warn", diff.cost_fallback_warn);
        csilk_json_add_bool(item_obj, "cost_drift_readonly_warn", diff.cost_drift_readonly_warn);
        csilk_json_add_bool(item_obj, "merged_duplicate", raw->merged_duplicate);
        csilk_json_add_number(item_obj, "confidence", raw->confidence);

        csilk_json_t* derived_arr = csilk_json_array();
        if (derived.derived_quantity) {
            csilk_json_array_append(derived_arr, csilk_json_string_new("quantity"));
        }
        if (derived.derived_cost_basis) {
            csilk_json_array_append(derived_arr, csilk_json_string_new("cost_basis"));
        }
        csilk_json_add_array(item_obj, "derived_fields", derived_arr);

        csilk_json_t* cands_arr = csilk_json_array();
        int           keep_cands = (cand_cnt > 5) ? 5 : cand_cnt;
        for (int j = 0; j < keep_cands; j++) {
            csilk_json_t* c_obj = csilk_json_object();
            csilk_json_add_string(c_obj, "symbol", top_cands[j].symbol);
            csilk_json_add_string(c_obj, "name", top_cands[j].name);
            csilk_json_add_string(c_obj, "source", top_cands[j].source);
            csilk_json_add_int(c_obj, "score", top_cands[j].score);
            csilk_json_array_append(cands_arr, c_obj);
        }
        csilk_json_add_array(item_obj, "candidates", cands_arr);

        csilk_json_array_append(out_items, item_obj);
    }

    csilk_json_add_array(res, "warnings", warnings);
    csilk_json_add_array(res, "items", out_items);

    if (out_result_json) {
        *out_result_json = csilk_json_serialize(res, NULL);
    }

    csilk_json_free(res);
    if (acct_assets) {
        csilk_json_free(acct_assets);
    }
    mf_category_repo_free_list(cats, cat_cnt);
    free(raw_items);
    csilk_json_free(parsed);
    return 0;
}

int64_t
holding_import_usecase_scan_submit(void*                            pool,
                                    const holding_import_scan_cmd_t* cmd,
                                    int*                             out_code,
                                    char*                            out_err,
                                    size_t                           err_cap,
                                    bool*                            out_deduplicated)
{
    if (out_code) {
        *out_code = 500;
    }
    if (out_err && err_cap > 0) {
        out_err[0] = '\0';
    }
    if (!pool || !cmd || cmd->user_id <= 0 || !cmd->images || cmd->image_count == 0 ||
        cmd->image_count > AI_VISION_STRUCTURED_MAX_IMAGES) {
        if (out_code) {
            *out_code = 1002;
        }
        if (out_err && err_cap > 0) {
            snprintf(out_err, err_cap, "请提供 1~5 张持仓截图");
        }
        return -1;
    }

    for (size_t i = 0; i < cmd->image_count; i++) {
        ai_vision_image_t img_chk;
        if (ai_vision_parse_data_url(cmd->images[i], &img_chk) != 0) {
            if (out_code) {
                *out_code = 1002;
            }
            if (out_err && err_cap > 0) {
                snprintf(out_err, err_cap, "第 %zu 张图片格式无效或超过 10MB 限制", i + 1);
            }
            return -1;
        }
    }

    int64_t ledger_id =
        (cmd->ledger_id > 0) ? cmd->ledger_id : ledger_get_default((csilk_db_pool_t*)pool, cmd->user_id);
    if (ledger_id <= 0) {
        if (out_code) {
            *out_code = 1002;
        }
        if (out_err && err_cap > 0) {
            snprintf(out_err, err_cap, "无效账本");
        }
        return -1;
    }

    {
        char scan_role[32] = {0};
        if (!ledger_get_user_role(
                (csilk_db_pool_t*)pool, ledger_id, cmd->user_id, scan_role, sizeof(scan_role)) ||
            (strcmp(scan_role, "owner") != 0 && strcmp(scan_role, "editor") != 0)) {
            if (out_code) {
                *out_code = 1004;
            }
            if (out_err && err_cap > 0) {
                snprintf(out_err, err_cap, "Forbidden: 无当前账本写入权限");
            }
            return -1;
        }
    }

    if (cmd->account_id > 0) {
        if (account_usecase_check_permission(
                pool, ledger_id, cmd->user_id, cmd->account_id, MF_ACCOUNT_ACTION_WRITE_TX) != 0) {
            if (out_code) {
                *out_code = 1004;
            }
            if (out_err && err_cap > 0) {
                snprintf(out_err, err_cap, "Forbidden: 目标账户无写入权限");
            }
            return -1;
        }
        account_usecase_result_t ac_res;
        if (account_usecase_get(pool, cmd->user_id, ledger_id, cmd->account_id, NULL, &ac_res) !=
            0) {
            if (out_code) {
                *out_code = ac_res.code ? ac_res.code : 1003;
            }
            if (out_err && err_cap > 0) {
                snprintf(out_err,
                         err_cap,
                         "%s",
                         ac_res.message[0] ? ac_res.message : "目标账户不存在");
            }
            return -1;
        }
    }

    holding_scan_task_arg_t* arg = calloc(1, sizeof(*arg));
    if (!arg) {
        return -1;
    }
    arg->account_id = cmd->account_id;
    arg->image_count = cmd->image_count;
    arg->images = calloc(cmd->image_count, sizeof(char*));
    if (!arg->images) {
        free(arg);
        return -1;
    }
    for (size_t i = 0; i < cmd->image_count; i++) {
        arg->images[i] = strdup(cmd->images[i]);
        if (!arg->images[i]) {
            holding_scan_task_cleanup(arg);
            return -1;
        }
    }
    if (cmd->platform_hint && cmd->platform_hint[0]) {
        arg->platform_hint = strdup(cmd->platform_hint);
    }
    if (cmd->model_override && cmd->model_override[0]) {
        arg->model_override = strdup(cmd->model_override);
    }
    if (cmd->provider_override && cmd->provider_override[0]) {
        arg->provider_override = strdup(cmd->provider_override);
    }

    bool    dedup = false;
    int64_t task_id = mf_async_task_submit((csilk_db_pool_t*)pool,
                                           cmd->user_id,
                                           ledger_id,
                                           "holding_screenshot_scan",
                                           NULL,
                                           "正在排队识别持仓截图",
                                           holding_scan_task_fn,
                                           arg,
                                           holding_scan_task_cleanup,
                                           &dedup);
    if (task_id <= 0) {
        if (out_err && err_cap > 0) {
            snprintf(out_err, err_cap, "提交异步持仓识别任务失败");
        }
        return -1;
    }
    if (out_code) {
        *out_code = 0;
    }
    if (out_deduplicated) {
        *out_deduplicated = dedup;
    }
    return task_id;
}
