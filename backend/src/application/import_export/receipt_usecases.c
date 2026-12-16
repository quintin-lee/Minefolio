#include "application/import_export/receipt_usecases.h"
#include "application/task/async_task_manager.h"
#include "infrastructure/repositories/category_repo_impl.h"
#include "infrastructure/repositories/import_rule_repo_impl.h"
#include "services/ai/model/vision_structured.h"
#include "services/ai/tools/mask.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static const char*
ci_strstr(const char* haystack, const char* needle)
{
    if (!haystack || !needle || !*needle) {
        return haystack;
    }
    size_t needle_len = strlen(needle);
    for (; *haystack; haystack++) {
        if (strncasecmp(haystack, needle, needle_len) == 0) {
            return haystack;
        }
    }
    return NULL;
}

static void
receipt_add_masked_string(csilk_json_t* obj, const char* key, const char* raw)
{
    if (!raw || !raw[0]) {
        csilk_json_add_string(obj, key, "");
        return;
    }
    size_t len = strlen(raw);
    char*  buf = malloc(len + 1);
    if (!buf) {
        csilk_json_add_string(obj, key, "");
        return;
    }
    ai_mask_pii_text(raw, buf, len + 1);
    csilk_json_add_string(obj, key, buf);
    free(buf);
}

typedef struct {
    char* image_url;
    char* model_override;
    char* provider_override;
} receipt_scan_task_arg_t;

static void
receipt_scan_task_cleanup(void* raw)
{
    receipt_scan_task_arg_t* arg = (receipt_scan_task_arg_t*)raw;
    if (!arg) {
        return;
    }
    if (arg->image_url) {
        explicit_bzero(arg->image_url, strlen(arg->image_url));
    }
    free(arg->image_url);
    free(arg->model_override);
    free(arg->provider_override);
    free(arg);
}

static csilk_json_t*
receipt_scan_execute_json(csilk_db_pool_t*         pool,
                          int64_t                  task_id,
                          int64_t                  user_id,
                          int64_t                  ledger_id,
                          receipt_scan_task_arg_t* targ,
                          char*                    err_buf,
                          size_t                   err_cap)
{
    if (task_id > 0) {
        mf_async_task_update_progress(pool, task_id, 15, "正在调用多模态模型识别票据");
    }

    static const char kReceiptPrompt[] =
        "你是一个专业的财务发票与票据识别助手。请识别用户上传的票据/发票/收据/"
        "支付凭单截图，并严格以标准 JSON 格式输出，不要包含任何 markdown "
        "代码块或解释文字。JSON 格式规范如下：\n"
        "{\n"
        "  \"date\": \"YYYY-MM-DD（如未能识别则为空字符串）\",\n"
        "  \"amount\": 数字（总支付/消费金额，例如 68.50）,\n"
        "  \"type\": \"expense 或 income，默认 expense\",\n"
        "  \"category\": \"分类名称（如 餐饮美食, 交通出行, 日用百货, 休闲娱乐, "
        "医疗保健, 住房物业, 服饰美容, 薪酬收入 等）\",\n"
        "  \"counterparty\": \"收款方/商户名称/交易对手\",\n"
        "  \"description\": \"商品或消费内容简述\",\n"
        "  \"currency\": \"币种，如 CNY, USD 等，默认 CNY\",\n"
        "  \"confidence\": 0.95\n"
        "}\n\n请识别这张发票/票据/凭证并输出上述 JSON。";

    const char*                imgs[1] = {targ->image_url};
    ai_vision_structured_req_t vreq = {
        .image_urls = imgs,
        .image_count = 1,
        .prompt = kReceiptPrompt,
        .model_override = targ->model_override,
        .provider_override = targ->provider_override,
        .max_tokens = 2048,
        .temperature = 0.1,
        .timeout_sec = 60,
    };

    char* ai_content = NULL;
    if (ai_vision_call_structured(&vreq, &ai_content, err_buf, err_cap) != 0) {
        return NULL;
    }

    if (task_id > 0) {
        mf_async_task_update_progress(pool, task_id, 80, "正在匹配账本分类与智能规则");
    }

    char*         json_str = ai_vision_extract_json_block(ai_content);
    csilk_json_t* parsed_result = json_str ? csilk_json_parse(json_str) : NULL;
    free(json_str);

    csilk_json_t* result = csilk_json_object();

    if (parsed_result && csilk_json_is_object(parsed_result)) {
        const char* date = csilk_json_get_string(parsed_result, "date");
        double      amount = db_get_num(parsed_result, "amount");
        char        amt_buf[64] = {0};
        const char* amt_str =
            db_get_decimal_str(parsed_result, "amount", amt_buf, sizeof(amt_buf));
        const char* type = csilk_json_get_string(parsed_result, "type");
        const char* cat_name = csilk_json_get_string(parsed_result, "category");
        const char* cp = csilk_json_get_string(parsed_result, "counterparty");
        const char* desc = csilk_json_get_string(parsed_result, "description");
        const char* curr = csilk_json_get_string(parsed_result, "currency");
        double      confidence = db_get_num(parsed_result, "confidence");

        csilk_json_add_string(result, "date", date ? date : "");
        csilk_json_add_number(result, "amount", amount);
        csilk_json_add_string(result, "amount_str", (amt_str && amt_str[0]) ? amt_str : "0");
        csilk_json_add_string(
            result, "type", (type && strcmp(type, "income") == 0) ? "income" : "expense");
        receipt_add_masked_string(result, "counterparty", cp);
        receipt_add_masked_string(result, "description", desc);
        csilk_json_add_string(result, "currency", (curr && curr[0]) ? curr : "CNY");
        csilk_json_add_number(result, "confidence", confidence > 0 ? confidence : 0.9);

        int64_t matched_cat_id = 0;
        char    matched_cat_name[128] = {0};

        if (cat_name && cat_name[0]) {
            mf_category_repo_find_by_name(pool,
                                          user_id,
                                          ledger_id,
                                          cat_name,
                                          &matched_cat_id,
                                          matched_cat_name,
                                          sizeof(matched_cat_name));
        }

        if (matched_cat_id <= 0) {
            csilk_json_t* rules = mf_import_rule_list(pool, user_id);
            if (rules) {
                size_t rule_count = csilk_json_array_size(rules);
                for (size_t i = 0; i < rule_count; i++) {
                    csilk_json_t* r = csilk_json_array_get(rules, i);
                    if (!r) {
                        continue;
                    }
                    int is_active =
                        csilk_json_get(r, "is_active") ? db_get_bool(r, "is_active") : 1;
                    if (!is_active) {
                        continue;
                    }

                    const char* kw = csilk_json_get_string(r, "keyword");
                    if (!kw || !kw[0]) {
                        continue;
                    }

                    int matched = 0;
                    if (cp && ci_strstr(cp, kw)) {
                        matched = 1;
                    }
                    if (!matched && desc && ci_strstr(desc, kw)) {
                        matched = 1;
                    }
                    if (!matched && cat_name && ci_strstr(cat_name, kw)) {
                        matched = 1;
                    }

                    if (matched) {
                        matched_cat_id = db_get_int(r, "category_id");
                        const char* r_cname = csilk_json_get_string(r, "category_name");
                        if (r_cname && r_cname[0]) {
                            strncpy(matched_cat_name, r_cname, sizeof(matched_cat_name) - 1);
                        }
                        break;
                    }
                }
                csilk_json_free(rules);
            }
        }

        csilk_json_add_number(result, "category_id", (double)matched_cat_id);
        csilk_json_add_string(result,
                              "category_name",
                              matched_cat_name[0] ? matched_cat_name : (cat_name ? cat_name : ""));
        csilk_json_free(parsed_result);
    } else {
        time_t    now = time(NULL);
        struct tm tm_info;
        localtime_r(&now, &tm_info);
        char date_str[32];
        strftime(date_str, sizeof(date_str), "%Y-%m-%d", &tm_info);

        csilk_json_add_string(result, "date", date_str);
        csilk_json_add_number(result, "amount", 0.0);
        csilk_json_add_string(result, "type", "expense");
        csilk_json_add_string(result, "counterparty", "");
        receipt_add_masked_string(result, "description", ai_content);
        csilk_json_add_string(result, "currency", "CNY");
        csilk_json_add_number(result, "confidence", 0.5);
        csilk_json_add_number(result, "category_id", 0);
        csilk_json_add_string(result, "category_name", "");
    }

    free(ai_content);
    return result;
}

static int
receipt_scan_task_fn(void*   pool,
                     int64_t task_id,
                     int64_t user_id,
                     int64_t ledger_id,
                     void*   arg,
                     char**  out_result_json,
                     char*   err_buf,
                     size_t  err_cap)
{
    receipt_scan_task_arg_t* targ = (receipt_scan_task_arg_t*)arg;
    if (!targ || !targ->image_url) {
        snprintf(err_buf, err_cap, "未提供票据图片数据");
        return -1;
    }

    if (err_buf && err_cap > 0) {
        err_buf[0] = '\0';
    }
    csilk_json_t* result = receipt_scan_execute_json(
        (csilk_db_pool_t*)pool, task_id, user_id, ledger_id, targ, err_buf, err_cap);
    if (!result) {
        if (err_buf && err_cap > 0 && err_buf[0] == '\0') {
            snprintf(err_buf, err_cap, "票据识别失败");
        }
        return -1;
    }

    if (out_result_json) {
        *out_result_json = csilk_json_serialize(result, NULL);
    }
    csilk_json_free(result);
    return 0;
}

int64_t
receipt_usecase_scan_submit_ledger(void*       pool,
                                   int64_t     user_id,
                                   int64_t     ledger_id,
                                   const char* image_url,
                                   const char* model_override,
                                   const char* provider_override,
                                   bool*       out_deduplicated)
{
    if (!pool || user_id <= 0 || !image_url || !image_url[0]) {
        return -1;
    }

    receipt_scan_task_arg_t* arg = calloc(1, sizeof(*arg));
    if (!arg) {
        return -1;
    }
    arg->image_url = strdup(image_url);
    if (!arg->image_url) {
        free(arg);
        return -1;
    }
    if (model_override && model_override[0]) {
        arg->model_override = strdup(model_override);
    }
    if (provider_override && provider_override[0]) {
        arg->provider_override = strdup(provider_override);
    }

    bool    dedup = false;
    int64_t task_id = mf_async_task_submit((csilk_db_pool_t*)pool,
                                           user_id,
                                           ledger_id > 0 ? ledger_id : 0,
                                           "receipt_scan",
                                           NULL,
                                           "正在排队识别票据图片",
                                           receipt_scan_task_fn,
                                           arg,
                                           receipt_scan_task_cleanup,
                                           &dedup);
    if (out_deduplicated) {
        *out_deduplicated = dedup;
    }
    return task_id;
}

int64_t
receipt_usecase_scan_submit(void*       pool,
                            int64_t     user_id,
                            const char* image_url,
                            const char* model_override,
                            const char* provider_override,
                            bool*       out_deduplicated)
{
    return receipt_usecase_scan_submit_ledger(
        pool, user_id, 0, image_url, model_override, provider_override, out_deduplicated);
}

int
receipt_scan_extract_structured(void*          pool,
                                int64_t        user_id,
                                int64_t        ledger_id,
                                const char*    image_url,
                                const char*    model_override,
                                const char*    provider_override,
                                csilk_json_t** out_receipt,
                                char*          err_buf,
                                size_t         err_cap)
{
    if (out_receipt) {
        *out_receipt = NULL;
    }
    if (!pool || user_id <= 0 || !image_url || !image_url[0]) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "未提供票据图片数据");
        }
        return -1;
    }
    if (err_buf && err_cap > 0) {
        err_buf[0] = '\0';
    }
    receipt_scan_task_arg_t targ = {
        .image_url = (char*)image_url,
        .model_override = (char*)model_override,
        .provider_override = (char*)provider_override,
    };
    csilk_json_t* res = receipt_scan_execute_json(
        (csilk_db_pool_t*)pool, 0, user_id, ledger_id, &targ, err_buf, err_cap);
    if (!res) {
        if (err_buf && err_cap > 0 && err_buf[0] == '\0') {
            snprintf(err_buf, err_cap, "票据识别失败");
        }
        return -1;
    }
    if (out_receipt) {
        *out_receipt = res;
    } else {
        csilk_json_free(res);
    }
    return 0;
}
