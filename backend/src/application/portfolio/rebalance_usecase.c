#include "application/portfolio/usecases.h"
#include "core/financial/currency.h"
#include "core/financial/decimal.h"
#include "core/financial/rebalance.h"
#include "domain/portfolio/rules.h"
#include "infrastructure/repositories/target_allocation_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "common/db.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct rebalance_bucket_accum {
    char      key[64];
    decimal_t current_value;
    double    target_weight_pct;
    int       asset_count;
} rebalance_bucket_accum_t;

static currency_t
rebalance_parse_cur_or_cny(const char* s)
{
    if (!s || !s[0]) {
        return CURRENCY_CNY;
    }
    currency_t c = currency_from_str(s);
    return currency_is_valid(c) ? c : CURRENCY_CNY;
}

static decimal_t
rebalance_convert_to_base(decimal_t amount, currency_t from_cur, currency_t base_cur)
{
    if (decimal_is_zero(amount) || currency_equals(from_cur, base_cur)) {
        return amount;
    }
    decimal_t r_from = decimal_one();
    if (!currency_equals(from_cur, CURRENCY_CNY) &&
        strcasecmp(currency_code(&from_cur), "RMB") != 0) {
        if (exchange_rate_get_to_cny_dec(currency_code(&from_cur), &r_from) != 0 ||
            !decimal_is_positive(r_from)) {
            r_from = decimal_one();
        }
    }
    decimal_t r_to = decimal_one();
    if (!currency_equals(base_cur, CURRENCY_CNY) &&
        strcasecmp(currency_code(&base_cur), "RMB") != 0) {
        if (exchange_rate_get_to_cny_dec(currency_code(&base_cur), &r_to) != 0 ||
            !decimal_is_positive(r_to)) {
            r_to = decimal_one();
        }
    }
    decimal_t in_cny = decimal_zero();
    if (decimal_mul(amount, r_from, &in_cny) != DECIMAL_OK) {
        return amount;
    }
    decimal_t out = decimal_zero();
    if (decimal_div(in_cny, r_to, 4, ROUND_HALF_UP, &out) != DECIMAL_OK) {
        return amount;
    }
    return out;
}

static rebalance_bucket_accum_t*
find_or_add_bucket(rebalance_bucket_accum_t** arr, size_t* count, size_t* cap, const char* key)
{
    for (size_t i = 0; i < *count; i++) {
        if (strcmp((*arr)[i].key, key) == 0) {
            return &(*arr)[i];
        }
    }
    if (*count == *cap) {
        size_t                    ncap = *cap ? (*cap * 2) : 16;
        rebalance_bucket_accum_t* tmp =
            (rebalance_bucket_accum_t*)realloc(*arr, ncap * sizeof(*tmp));
        if (!tmp) {
            return NULL;
        }
        *arr = tmp;
        *cap = ncap;
    }
    rebalance_bucket_accum_t* b = &(*arr)[(*count)++];
    memset(b, 0, sizeof(*b));
    snprintf(b->key, sizeof(b->key), "%s", key);
    b->current_value = decimal_zero();
    return b;
}

static int
cmp_rebalance_result_desc(const void* a, const void* b)
{
    const mf_rebalance_bucket_result_t* ra = (const mf_rebalance_bucket_result_t*)a;
    const mf_rebalance_bucket_result_t* rb = (const mf_rebalance_bucket_result_t*)b;
    double                              wa = fmax(ra->target_weight_pct, ra->current_weight_pct);
    double                              wb = fmax(rb->target_weight_pct, rb->current_weight_pct);
    if (fabs(wb - wa) > 1e-6) {
        return (wb > wa) ? 1 : -1;
    }
    return strcmp(ra->bucket_key, rb->bucket_key);
}

static csilk_json_t*
build_preset_buckets_json(const char* dimension)
{
    static const char* k_ac[] = {
        "stock", "fund", "bond", "cash", "commodity", "crypto", "real_estate", "other"};
    static const char* k_cur[] = {"CNY", "USD", "HKD", "EUR", "JPY", "GBP", "SGD"};
    static const char* k_mkt[] = {"cn", "hk", "us", "crypto", "commodity", "global"};

    const char* const* keys = k_ac;
    size_t             n    = sizeof(k_ac) / sizeof(k_ac[0]);
    if (strcmp(dimension, "currency") == 0) {
        keys = k_cur;
        n    = sizeof(k_cur) / sizeof(k_cur[0]);
    } else if (strcmp(dimension, "market") == 0) {
        keys = k_mkt;
        n    = sizeof(k_mkt) / sizeof(k_mkt[0]);
    }

    csilk_json_t* arr = csilk_json_array();
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "bucket_key", keys[i]);
        csilk_json_add_string(item, "label", mf_rebalance_bucket_label(dimension, keys[i]));
        csilk_json_array_append(arr, item);
    }
    return arr;
}

static void
normalize_bucket_key(const char* dimension, const char* raw, char out[64])
{
    out[0] = '\0';
    if (!raw) {
        return;
    }
    while (*raw && isspace((unsigned char)*raw)) {
        raw++;
    }
    snprintf(out, 64, "%s", raw);
    size_t len = strlen(out);
    while (len > 0 && isspace((unsigned char)out[len - 1])) {
        out[--len] = '\0';
    }
    bool upper = (dimension && strcmp(dimension, "currency") == 0);
    for (size_t i = 0; i < len; i++) {
        out[i] = upper ? (char)toupper((unsigned char)out[i])
                       : (char)tolower((unsigned char)out[i]);
    }
}

int
portfolio_usecase_get_rebalance(csilk_db_pool_t*                                  pool,
                                const query_portfolio_rebalance_cmd_t* cmd,
                                csilk_json_t**                         out_json,
                                portfolio_usecase_result_t*            out_res)
{
    if (!pool || !cmd || cmd->user_id <= 0 || !out_json || !out_res) {
        if (out_res) {
            out_res->code = 400;
            snprintf(out_res->message, sizeof(out_res->message), "无效的查询参数");
        }
        return -1;
    }

    *out_json           = NULL;
    out_res->code       = 0;
    out_res->message[0] = '\0';

    const char* dimension =
        (cmd->dimension && cmd->dimension[0]) ? cmd->dimension : "asset_class";
    if (!mf_rebalance_is_valid_dimension(dimension)) {
        out_res->code = 400;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "不支持的维度，请使用 asset_class / currency / market");
        return -1;
    }

    const char* base_cur_str =
        (cmd->base_currency && cmd->base_currency[0]) ? cmd->base_currency : "CNY";
    currency_t base_cur  = rebalance_parse_cur_or_cny(base_cur_str);
    double     threshold = (isfinite(cmd->drift_threshold_pct) && cmd->drift_threshold_pct >= 0.0)
                               ? cmd->drift_threshold_pct
                               : 5.0;
    double     add_cash  = (isfinite(cmd->additional_cash) && cmd->additional_cash > 0.0)
                               ? cmd->additional_cash
                               : 0.0;

    rebalance_bucket_accum_t* acc     = NULL;
    size_t                    n_acc   = 0;
    size_t                    cap_acc = 0;

    csilk_json_t* asset_rows =
        mf_target_allocation_repo_get_assets(pool, cmd->user_id, cmd->ledger_id);
    size_t n_assets =
        (asset_rows && csilk_json_is_array(asset_rows)) ? csilk_json_array_size(asset_rows) : 0;

    for (size_t i = 0; i < n_assets; i++) {
        csilk_json_t* r     = csilk_json_array_get(asset_rows, i);
        const char*   sym   = csilk_json_get_string(r, "symbol");
        const char*   cur_s = csilk_json_get_string(r, "currency");
        const char*   atype = csilk_json_get_string(r, "asset_type");
        decimal_t     val_d = db_get_decimal(r, "current_value");
        if (!decimal_is_positive(val_d)) {
            double vnum = db_get_num(r, "current_value");
            if (vnum <= 0.0) {
                continue;
            }
            decimal_from_double(vnum, 4, &val_d);
        }

        currency_t acur  = rebalance_parse_cur_or_cny(cur_s);
        decimal_t  val_b = rebalance_convert_to_base(val_d, acur, base_cur);

        char key[64] = {0};
        if (strcmp(dimension, "currency") == 0) {
            snprintf(key, sizeof(key), "%s", currency_code(&acur));
        } else if (strcmp(dimension, "market") == 0) {
            mf_rebalance_classify_market(sym, atype, currency_code(&acur), key, sizeof(key));
        } else {
            mf_rebalance_classify_asset_class(atype, key, sizeof(key));
        }

        rebalance_bucket_accum_t* b = find_or_add_bucket(&acc, &n_acc, &cap_acc, key);
        if (b) {
            decimal_t sum = decimal_zero();
            if (decimal_add(b->current_value, val_b, &sum) == DECIMAL_OK) {
                b->current_value = sum;
            }
            b->asset_count++;
        }
    }
    if (asset_rows) {
        csilk_json_free(asset_rows);
    }

    int64_t       lid         = cmd->ledger_id > 0 ? cmd->ledger_id : 0;
    csilk_json_t* target_rows = mf_target_allocation_repo_list(pool, cmd->user_id, lid, dimension);
    size_t        n_targets =
        (target_rows && csilk_json_is_array(target_rows)) ? csilk_json_array_size(target_rows) : 0;

    for (size_t i = 0; i < n_targets; i++) {
        csilk_json_t* tr = csilk_json_array_get(target_rows, i);
        const char*   rk = csilk_json_get_string(tr, "bucket_key");
        double        tw = db_get_num(tr, "target_weight");
        if (!rk || !rk[0] || tw <= 0.0) {
            continue;
        }
        char norm_key[64];
        normalize_bucket_key(dimension, rk, norm_key);
        rebalance_bucket_accum_t* b = find_or_add_bucket(&acc, &n_acc, &cap_acc, norm_key);
        if (b) {
            b->target_weight_pct = tw;
        }
    }
    if (target_rows) {
        csilk_json_free(target_rows);
    }

    mf_rebalance_bucket_input_t*  inputs = NULL;
    mf_rebalance_bucket_result_t* res    = NULL;
    if (n_acc > 0) {
        inputs = (mf_rebalance_bucket_input_t*)calloc(n_acc, sizeof(*inputs));
        res    = (mf_rebalance_bucket_result_t*)calloc(n_acc, sizeof(*res));
        if (!inputs || !res) {
            free(inputs);
            free(res);
            free(acc);
            out_res->code = 500;
            snprintf(out_res->message, sizeof(out_res->message), "内存分配失败");
            return -1;
        }
        for (size_t i = 0; i < n_acc; i++) {
            snprintf(inputs[i].bucket_key, sizeof(inputs[0].bucket_key), "%s", acc[i].key);
            inputs[i].current_value     = decimal_to_double(acc[i].current_value);
            inputs[i].target_weight_pct = acc[i].target_weight_pct;
            inputs[i].asset_count       = acc[i].asset_count;
        }
    }

    mf_rebalance_summary_t summary;
    mf_rebalance_compute(dimension, inputs, n_acc, add_cash, threshold, res, &summary);
    if (n_acc > 1 && res) {
        qsort(res, n_acc, sizeof(*res), cmp_rebalance_result_desc);
    }

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_string(resp, "dimension", dimension);
    csilk_json_add_string(resp, "base_currency", currency_code(&base_cur));
    csilk_json_add_bool(resp, "has_data", summary.total_value > 0.01 || summary.has_targets);

    csilk_json_t* sum_obj = csilk_json_object();
    csilk_json_add_number(sum_obj, "total_value", mf_round_to_decimals(summary.total_value, 2));
    csilk_json_add_number(
        sum_obj, "projected_total_value", mf_round_to_decimals(summary.projected_total_value, 2));
    csilk_json_add_number(
        sum_obj, "additional_cash", mf_round_to_decimals(summary.additional_cash, 2));
    csilk_json_add_number(
        sum_obj, "drift_threshold_pct", mf_round_to_decimals(summary.drift_threshold_pct, 2));
    csilk_json_add_number(
        sum_obj, "target_weight_sum_pct", mf_round_to_decimals(summary.target_weight_sum_pct, 2));
    csilk_json_add_number(
        sum_obj, "max_abs_drift_pct", mf_round_to_decimals(summary.max_abs_drift_pct, 2));
    csilk_json_add_number(
        sum_obj, "total_buy_amount", mf_round_to_decimals(summary.total_buy_amount, 2));
    csilk_json_add_number(
        sum_obj, "total_sell_amount", mf_round_to_decimals(summary.total_sell_amount, 2));
    csilk_json_add_number(
        sum_obj, "turnover_amount", mf_round_to_decimals(summary.turnover_amount, 2));
    csilk_json_add_int(sum_obj, "needs_rebalance_count", summary.needs_rebalance_count);
    csilk_json_add_bool(sum_obj, "has_targets", summary.has_targets);
    csilk_json_add_object(resp, "summary", sum_obj);

    csilk_json_t* buckets_arr = csilk_json_array();
    for (size_t i = 0; i < n_acc && res; i++) {
        csilk_json_t* item = csilk_json_object();
        csilk_json_add_string(item, "bucket_key", res[i].bucket_key);
        csilk_json_add_string(item, "label", res[i].label);
        csilk_json_add_number(item, "current_value", mf_round_to_decimals(res[i].current_value, 2));
        csilk_json_add_number(
            item, "current_weight_pct", mf_round_to_decimals(res[i].current_weight_pct, 2));
        csilk_json_add_number(
            item, "target_weight_pct", mf_round_to_decimals(res[i].target_weight_pct, 2));
        csilk_json_add_number(item, "drift_pct", mf_round_to_decimals(res[i].drift_pct, 2));
        csilk_json_add_number(item, "target_value", mf_round_to_decimals(res[i].target_value, 2));
        csilk_json_add_number(item, "delta_amount", mf_round_to_decimals(res[i].delta_amount, 2));
        csilk_json_add_string(item, "action", res[i].action);
        csilk_json_add_bool(item, "needs_rebalance", res[i].needs_rebalance);
        csilk_json_add_int(item, "asset_count", res[i].asset_count);
        csilk_json_array_append(buckets_arr, item);
    }
    csilk_json_add_array(resp, "buckets", buckets_arr);
    csilk_json_add_array(resp, "preset_buckets", build_preset_buckets_json(dimension));

    *out_json = resp;

    free(inputs);
    free(res);
    free(acc);
    return 0;
}

int
portfolio_usecase_save_target_allocations(csilk_db_pool_t*                                pool,
                                          const save_target_allocations_cmd_t* cmd,
                                          csilk_json_t**                       out_json,
                                          portfolio_usecase_result_t*          out_res)
{
    if (!pool || !cmd || cmd->user_id <= 0 || !out_json || !out_res) {
        if (out_res) {
            out_res->code = 400;
            snprintf(out_res->message, sizeof(out_res->message), "无效的请求参数");
        }
        return -1;
    }

    *out_json           = NULL;
    out_res->code       = 0;
    out_res->message[0] = '\0';

    if (!mf_rebalance_is_valid_dimension(cmd->dimension)) {
        out_res->code = 400;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "不支持的维度，请使用 asset_class / currency / market");
        return -1;
    }

    mf_target_allocation_entry_t* clean =
        cmd->item_count > 0
            ? (mf_target_allocation_entry_t*)calloc(cmd->item_count, sizeof(*clean))
            : NULL;
    if (cmd->item_count > 0 && !clean) {
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "内存分配失败");
        return -1;
    }

    size_t n_clean = 0;
    double sum_w   = 0.0;

    for (size_t i = 0; i < cmd->item_count; i++) {
        char norm_key[64];
        normalize_bucket_key(cmd->dimension, cmd->items[i].bucket_key, norm_key);
        double w = cmd->items[i].target_weight_pct;
        if (!norm_key[0] || !isfinite(w) || w < 0.0 || w > 100.0) {
            free(clean);
            out_res->code = 400;
            snprintf(out_res->message, sizeof(out_res->message), "目标权重必须在 0~100 之间且键名非空");
            return -1;
        }
        for (size_t j = 0; j < n_clean; j++) {
            if (strcmp(clean[j].bucket_key, norm_key) == 0) {
                free(clean);
                out_res->code = 400;
                snprintf(out_res->message, sizeof(out_res->message), "存在重复的配置维度键: %s", norm_key);
                return -1;
            }
        }
        if (w > 0.0) {
            snprintf(clean[n_clean].bucket_key, sizeof(clean[0].bucket_key), "%s", norm_key);
            clean[n_clean].target_weight_pct = w;
            n_clean++;
            sum_w += w;
        }
    }

    if (n_clean > 0 && fabs(sum_w - 100.0) > 0.01) {
        free(clean);
        out_res->code = 400;
        snprintf(out_res->message,
                 sizeof(out_res->message),
                 "目标权重合计必须等于 100%%（当前为 %.2f%%）",
                 sum_w);
        return -1;
    }

    int64_t lid = cmd->ledger_id > 0 ? cmd->ledger_id : 0;
    if (mf_target_allocation_repo_replace(pool, cmd->user_id, lid, cmd->dimension, clean, n_clean) !=
        0) {
        free(clean);
        out_res->code = 500;
        snprintf(out_res->message, sizeof(out_res->message), "保存目标资产配置失败");
        return -1;
    }
    free(clean);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_string(resp, "dimension", cmd->dimension);
    csilk_json_add_int(resp, "saved_count", (int)n_clean);
    csilk_json_add_number(
        resp, "target_weight_sum_pct", mf_round_to_decimals(n_clean > 0 ? sum_w : 0.0, 2));
    *out_json = resp;
    return 0;
}
