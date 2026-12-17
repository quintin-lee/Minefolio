#include "services/ai/ai_news_service.h"
#include "services/ai/model/provider.h"
#include "services/ai/tools/mask.h"
#include "services/ai/runtime/loop.h"
#include "services/ai/runtime/context.h"
#include "services/ai/trace/trace.h"
#include "services/ai_service.h"
#include "application/ai/config_provider.h"
#include "application/notification/usecases.h"
#include "common/db.h"
#include "domain/ai/rules.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <pthread.h>

#include "services/ai/ai_news_service_internal.h"

void
get_local_date_str(char* out, size_t sz)
{
    time_t    now = time(NULL);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    snprintf(out, sz, "%04d-%02d-%02d", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday);
}

int64_t
resolve_user_ledger_id(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (ledger_id > 0) {
        return ledger_id;
    }
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    csilk_json_t* row = csilk_db_query_param_json(
        pool,
        "SELECT id FROM ledgers WHERE owner_id=? AND is_default=1 LIMIT 1",
        (const char*[]){uid_str, NULL});
    int64_t def_id = 0;
    if (row && csilk_json_array_size(row) > 0) {
        def_id = db_get_int(csilk_json_array_get(row, 0), "id");
    }
    if (row) {
        csilk_json_free(row);
    }
    return def_id;
}

int64_t
resolve_digest_user_id(csilk_db_pool_t* pool, int64_t preferred_user_id)
{
    if (!pool) {
        return 0;
    }
    if (preferred_user_id > 0) {
        char uid_str[32];
        snprintf(uid_str, sizeof(uid_str), "%lld", (long long)preferred_user_id);
        csilk_json_t* row = csilk_db_query_param_json(
            pool, "SELECT id FROM users WHERE id=? LIMIT 1", (const char*[]){uid_str, NULL});
        int found = (row && csilk_json_array_size(row) > 0);
        if (row) {
            csilk_json_free(row);
        }
        if (found) {
            return preferred_user_id;
        }
    }
    csilk_json_t* row = csilk_db_query_json(
        pool,
        "SELECT id FROM users ORDER BY CASE WHEN role='admin' THEN 0 ELSE 1 END, id ASC LIMIT 1");
    int64_t uid = 0;
    if (row && csilk_json_array_size(row) > 0) {
        uid = db_get_int(csilk_json_array_get(row, 0), "id");
    }
    if (row) {
        csilk_json_free(row);
    }
    return uid;
}

int
ai_news_mask_portfolio(const csilk_json_t* assets_json,
                       csilk_json_t**      out_masked_json,
                       double*             out_total_value)
{
    if (!out_masked_json) {
        return -1;
    }
    *out_masked_json = csilk_json_array();
    if (out_total_value) {
        *out_total_value = 0.0;
    }
    if (!assets_json || !csilk_json_is_array(assets_json)) {
        return 0;
    }

    size_t sz = csilk_json_array_size(assets_json);
    if (sz == 0) {
        return 0;
    }

    /* 1. 统计有效投资总市值 */
    double total = 0.0;
    for (size_t i = 0; i < sz; i++) {
        csilk_json_t* item = csilk_json_array_get(assets_json, i);
        if (!item) {
            continue;
        }
        double val = db_get_num(item, "current_value");
        if (val > 0.0) {
            total += val;
        }
    }
    if (out_total_value) {
        *out_total_value = total;
    }

    /* 2. 构建脱敏条目，按百分比归一化 */
    for (size_t i = 0; i < sz; i++) {
        csilk_json_t* item = csilk_json_array_get(assets_json, i);
        if (!item) {
            continue;
        }
        const char* name = csilk_json_get_string(item, "asset_name");
        if (!name || !name[0]) {
            name = csilk_json_get_string(item, "name");
        }
        const char* cat = csilk_json_get_string(item, "asset_type");
        if (!cat || !cat[0]) {
            cat = csilk_json_get_string(item, "category");
        }
        double val = db_get_num(item, "current_value");

        double pct = 0.0;
        if (total > 0.0 && val > 0.0) {
            pct = (val / total) * 100.0;
        }

        char weight_buf[32];
        snprintf(weight_buf, sizeof(weight_buf), "%.1f%%", pct);

        char masked_name[256] = {0};
        if (name && name[0]) {
            ai_mask_pii_text(name, masked_name, sizeof(masked_name));
        }

        csilk_json_t* masked_item = csilk_json_object();
        csilk_json_add_string(masked_item, "name", masked_name);
        csilk_json_add_string(masked_item, "category", cat ? cat : "");
        csilk_json_add_string(masked_item, "weight", weight_buf);

        csilk_json_array_append(*out_masked_json, masked_item);
    }

    return 0;
}

csilk_json_t*
ai_news_get_or_create_digest_for_user(csilk_db_pool_t* pool,
                                      int64_t          user_id,
                                      const char*      report_date,
                                      int              force_refresh)
{
    if (!pool) {
        return NULL;
    }
    char date_buf[32];
    if (report_date && report_date[0] && strlen(report_date) == 10) {
        snprintf(date_buf, sizeof(date_buf), "%s", report_date);
    } else {
        get_local_date_str(date_buf, sizeof(date_buf));
    }

    if (!force_refresh) {
        csilk_json_t* existing =
            csilk_db_query_param_json(pool,
                                      "SELECT id, digest_date, title, macro_summary, "
                                      "sector_impacts, sources, model_used, token_cost "
                                      "FROM market_news_digests WHERE digest_date=? LIMIT 1",
                                      (const char*[]){date_buf, NULL});
        if (existing && csilk_json_array_size(existing) > 0) {
            csilk_json_t* first = csilk_json_copy(csilk_json_array_get(existing, 0));
            csilk_json_free(existing);
            return first;
        }
        if (existing) {
            csilk_json_free(existing);
        }
    }

    /* 准备生成 Stage 1 全局大盘摘要 */
    const char* news_text = "今日宏观要闻：\n"
                            "1. 美联储会议纪要显示多数官员支持 Q4 降息 25bp，美股三大期货高开\n"
                            "2. A 股沪指涨 1.2% 站上 3100 点，新能源/光伏板块领涨超 3%\n"
                            "3. 国际金价突破 2400 美元/盎司，创历史新高\n"
                            "4. 人民币汇率企稳回升至 7.10 附近\n"
                            "5. 国内 10 年期国债收益率下行至 2.15%，债市走强";

    static const char* DIGEST_SYSTEM_PROMPT =
        "你是一位宏观金融与资本市场研究专家。请分析今日金融要闻，输出纯 Markdown "
        "格式的宏观与板块概括。\n"
        "包含两个核心板块：\n"
        "## 市场宏观主线\n"
        "(2-3句话总结宏观流动性与核心资产方向)\n\n"
        "## 行业板块影响\n"
        "(列举3-5个主要受影响板块，标明板块名、利好/利空/中性，以及核心驱动逻辑)";

    int64_t             digest_uid = resolve_digest_user_id(pool, user_id);
    char                model_used[128] = {0};
    ai_runtime_result_t res = {0};

    if (digest_uid > 0) {
        ai_runtime_context_t ctx;
        ai_runtime_context_init(&ctx);
        ctx.user_id = digest_uid;
        ctx.session_id = 0;
        ctx.disable_tools = true;
        ctx.disable_stream = false;
        ctx.limits.max_iterations = 1;
        ctx.limits.timeout_ms = ai_news_stage_timeout_ms(60000);
        ctx.limits.token_budget = 8192;
        ctx.temperature = 0.3;
        ctx.max_tokens = 1536;
        ctx.cancel_token = ai_news_cancel_token();
        if (ctx.metadata) {
            csilk_json_add_string(ctx.metadata, "privacy_mode", "ratio_only");
        }

        /* 获取默认模型 */
        {
            ai_config_t* acfg = ai_config_acquire();
            if (acfg && acfg->default_model[0]) {
                snprintf(ctx.model_name, sizeof(ctx.model_name), "%s", acfg->default_model);
                snprintf(model_used, sizeof(model_used), "%s", acfg->default_model);
            }
            if (acfg) {
                ai_config_release(acfg);
            }
        }

        csilk_json_t* msgs = ctx.messages;
        csilk_json_t* sys = csilk_json_object();
        csilk_json_add_string(sys, "role", "system");
        csilk_json_add_string(sys, "content", DIGEST_SYSTEM_PROMPT);
        csilk_json_array_append(msgs, sys);

        csilk_json_t* usr = csilk_json_object();
        csilk_json_add_string(usr, "role", "user");
        csilk_json_add_string(usr, "content", news_text);
        csilk_json_array_append(msgs, usr);
        ctx.messages = msgs;

        ai_trace_t* trace = NULL;
        res = ai_runtime_execute(pool, &ctx, &trace);
        ai_runtime_context_free(&ctx);
        if (trace) {
            ai_trace_destroy(trace);
        }
    } else {
        CSILK_LOG_W(
            "ai_news_get_or_create_digest: no valid user in users table, using fallback digest");
    }

    bool used_llm =
        (res.status.code == AI_RUNTIME_ERR_OK && res.final_content && res.final_content[0] != '\0');
    if (!used_llm) {
        if (digest_uid > 0) {
            CSILK_LOG_W("ai_news_get_or_create_digest(%s): LLM unavailable (code=%d, msg=%s, "
                        "detail=%s), using fallback digest",
                        date_buf,
                        (int)res.status.code,
                        res.status.message,
                        res.status.detail);
        }
        model_used[0] = '\0';
    }

    char title_buf[128];
    snprintf(title_buf, sizeof(title_buf), "每日市场脉搏 — %s", date_buf);
    const char* macro_summary = used_llm
                                    ? res.final_content
                                    : "今日宏观偏暖，降息预期推动核心资产与权益市场反弹。";

    const char* sector_impacts =
        "[{\"sector\":\"新能源/光伏\",\"trend\":\"利好\",\"reason\":\"板块领涨超3%\"},"
        "{\"sector\":\"黄金/贵金属\",\"trend\":\"利好\",\"reason\":\"金价创新高突破2400美元\"},"
        "{\"sector\":\"债市/固收\",\"trend\":\"利好\",\"reason\":\"10年期国债收益率下行\"}]";

    char cost_buf[32] = "0.0";
    if (used_llm && res.stats.total_cost > 0) {
        snprintf(cost_buf, sizeof(cost_buf), "%.6f", res.stats.total_cost);
    }

    const char* upsert_sql =
        used_llm ? "INSERT INTO market_news_digests (digest_date, title, macro_summary, "
                   "sector_impacts, sources, model_used, token_cost) "
                   "VALUES (?, ?, ?, ?, '[]', ?, ?) "
                   "ON CONFLICT(digest_date) DO UPDATE SET "
                   "title=excluded.title, macro_summary=excluded.macro_summary, "
                   "sector_impacts=excluded.sector_impacts, "
                   "model_used=excluded.model_used, token_cost=excluded.token_cost"
                 : "INSERT INTO market_news_digests (digest_date, title, macro_summary, "
                   "sector_impacts, sources, model_used, token_cost) "
                   "VALUES (?, ?, ?, ?, '[]', ?, ?) "
                   "ON CONFLICT(digest_date) DO NOTHING";

    csilk_db_exec_param(
        pool,
        upsert_sql,
        (const char*[]){
            date_buf, title_buf, macro_summary, sector_impacts, model_used, cost_buf, NULL});

    free(res.final_content);

    csilk_json_t* created =
        csilk_db_query_param_json(pool,
                                  "SELECT id, digest_date, title, macro_summary, sector_impacts, "
                                  "sources, model_used, token_cost "
                                  "FROM market_news_digests WHERE digest_date=? LIMIT 1",
                                  (const char*[]){date_buf, NULL});
    if (created && csilk_json_array_size(created) > 0) {
        csilk_json_t* first = csilk_json_copy(csilk_json_array_get(created, 0));
        csilk_json_free(created);
        return first;
    }
    if (created) {
        csilk_json_free(created);
    }
    return NULL;
}

csilk_json_t*
ai_news_get_or_create_digest(csilk_db_pool_t* pool, const char* report_date, int force_refresh)
{
    return ai_news_get_or_create_digest_for_user(pool, 0, report_date, force_refresh);
}
