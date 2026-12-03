/**
 * @file ai_news_service.c
 * @brief AI 每日金融资讯分析与持仓影响评估服务（两阶段解耦与持仓脱敏隔离）。
 *
 * 架构：
 *   Stage 1: 全局宏观大盘摘要生成 (market_news_digests) —— 每日全站运行 1 次，零个人隐私；
 *   Stage 2: 用户持仓隔离与脱敏映射 (ai_news_reports) —— 绑定 user_id + ledger_id，绝对金额脱敏为百分比。
 */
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

static void
get_local_date_str(char* out, size_t sz)
{
    time_t    now = time(NULL);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    snprintf(out, sz, "%04d-%02d-%02d", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday);
}

static int64_t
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

static int64_t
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

static csilk_json_t*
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
        ctx.disable_stream = true;
        ctx.limits.max_iterations = 1;
        ctx.limits.token_budget = 8192;
        ctx.temperature = 0.3;
        ctx.max_tokens = 1024;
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

    char title_buf[128];
    snprintf(title_buf, sizeof(title_buf), "每日市场脉搏 — %s", date_buf);
    const char* macro_summary = res.final_content
                                    ? res.final_content
                                    : "今日宏观偏暖，降息预期推动核心资产与权益市场反弹。";

    const char* sector_impacts =
        "[{\"sector\":\"新能源/光伏\",\"trend\":\"利好\",\"reason\":\"板块领涨超3%\"},"
        "{\"sector\":\"黄金/贵金属\",\"trend\":\"利好\",\"reason\":\"金价创新高突破2400美元\"},"
        "{\"sector\":\"债市/固收\",\"trend\":\"利好\",\"reason\":\"10年期国债收益率下行\"}]";

    char cost_buf[32] = "0.0";
    if (res.stats.total_cost > 0) {
        snprintf(cost_buf, sizeof(cost_buf), "%.6f", res.stats.total_cost);
    }

    csilk_db_exec_param(
        pool,
        "INSERT INTO market_news_digests (digest_date, title, macro_summary, sector_impacts, "
        "sources, model_used, token_cost) "
        "VALUES (?, ?, ?, ?, '[]', ?, ?) "
        "ON CONFLICT(digest_date) DO UPDATE SET "
        "title=excluded.title, macro_summary=excluded.macro_summary, "
        "sector_impacts=excluded.sector_impacts, "
        "model_used=excluded.model_used, token_cost=excluded.token_cost",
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

/* 后台 worker 参数（堆分配，detached 线程使用） */
typedef struct {
    csilk_db_pool_t* pool;
    int64_t          user_id;
    int64_t          ledger_id;
    int64_t          report_id;
} news_worker_arg_t;

static int ai_news_execute_analysis(csilk_db_pool_t* pool,
                                    int64_t          user_id,
                                    int64_t          ledger_id,
                                    int64_t          report_id,
                                    const char*      report_date);
void*      ai_news_execute_analysis_wrapper(void* p);

static void
ai_news_build_summary(const char* markdown, char* out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!markdown || !markdown[0]) {
        return;
    }
    const char* p = markdown;
    while (*p == '#' || *p == '*' || *p == '>' || *p == '-' || *p == ' ' || *p == '\t' ||
           *p == '\r' || *p == '\n') {
        p++;
    }
    size_t j = 0;
    size_t max_bytes = (cap > 4) ? (cap - 4) : 0;
    bool   last_space = false;
    bool   truncated = false;
    while (*p != '\0') {
        unsigned char c = (unsigned char)*p;
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!last_space && j > 0) {
                if (j + 1 > max_bytes) {
                    truncated = true;
                    break;
                }
                out[j++] = ' ';
                last_space = true;
            }
            p++;
            continue;
        }
        if ((c == '#' || c == '*') && (last_space || j == 0)) {
            p++;
            continue;
        }
        size_t clen = 1;
        if ((c & 0x80) == 0) {
            clen = 1;
        } else if ((c & 0xE0) == 0xC0) {
            clen = 2;
        } else if ((c & 0xF0) == 0xE0) {
            clen = 3;
        } else if ((c & 0xF8) == 0xF0) {
            clen = 4;
        }
        bool ok = true;
        for (size_t k = 1; k < clen; k++) {
            if (p[k] == '\0' || ((unsigned char)p[k] & 0xC0) != 0x80) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            p++;
            continue;
        }
        if (j + clen > max_bytes) {
            truncated = true;
            break;
        }
        memcpy(out + j, p, clen);
        j += clen;
        p += clen;
        last_space = false;
    }
    while (j > 0 && out[j - 1] == ' ') {
        j--;
    }
    if (truncated && j + 3 < cap) {
        memcpy(out + j, "...", 3);
        j += 3;
    }
    out[j] = '\0';
}

/**
 * @brief 执行单次用户持仓脱敏分析并更新报告状态 (Stage 2)
 */
static int
ai_news_execute_analysis(csilk_db_pool_t* pool,
                         int64_t          user_id,
                         int64_t          ledger_id,
                         int64_t          report_id,
                         const char*      report_date)
{
    char date_str[32];
    if (report_date && report_date[0] && strlen(report_date) == 10) {
        snprintf(date_str, sizeof(date_str), "%s", report_date);
    } else {
        get_local_date_str(date_str, sizeof(date_str));
    }
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    /* 1. 获取 Stage 1 全局公共大盘摘要 */
    csilk_json_t* digest = ai_news_get_or_create_digest_for_user(pool, user_id, date_str, 0);
    int64_t       digest_id = 0;
    const char*   macro_summary = NULL;
    const char*   sector_impacts = NULL;
    if (digest) {
        digest_id = db_get_int(digest, "id");
        macro_summary = csilk_json_get_string(digest, "macro_summary");
        sector_impacts = csilk_json_get_string(digest, "sector_impacts");
    }

    /* 2. 获取用户指定账本持仓（非现金/非负债，遵守账户级 RBAC 与共享账本权限） */
    csilk_json_t* raw_assets = NULL;
    if (ledger_id > 0) {
        raw_assets = csilk_db_query_param_json(
            pool,
            "SELECT a.id, a.name as asset_name, COALESCE(c.asset_type, '') as asset_type, "
            "       COALESCE(a.current_value, 0) as current_value "
            "FROM assets a LEFT JOIN categories c ON c.id = a.category_id "
            "WHERE a.ledger_id = ? AND (a.user_id = ? OR "
            "EXISTS (SELECT 1 FROM ledgers _l WHERE _l.id = a.ledger_id AND _l.owner_id = ?) OR "
            "EXISTS (SELECT 1 FROM ledger_members lm WHERE lm.ledger_id = a.ledger_id AND "
            "lm.user_id = ?)) "
            "AND COALESCE(c.asset_type, '') NOT IN "
            "('cash','loan','credit_card','other_liability') "
            "AND (a.account_id IS NULL OR a.account_id <= 0 OR "
            "EXISTS (SELECT 1 FROM accounts _ac JOIN ledgers _l2 ON _l2.id = _ac.ledger_id WHERE "
            "_ac.id = a.account_id AND _l2.owner_id = ?) OR "
            "NOT EXISTS (SELECT 1 FROM account_permissions _ap WHERE _ap.account_id = "
            "a.account_id AND _ap.user_id = ? AND (_ap.permission_level = 'none' OR "
            "_ap.mask_balance != 0))) "
            "ORDER BY a.current_value DESC LIMIT 15",
            (const char*[]){lid_str, uid_str, uid_str, uid_str, uid_str, uid_str, NULL});
    } else {
        raw_assets = csilk_db_query_param_json(
            pool,
            "SELECT a.id, a.name as asset_name, COALESCE(c.asset_type, '') as asset_type, "
            "       COALESCE(a.current_value, 0) as current_value "
            "FROM assets a LEFT JOIN categories c ON c.id = a.category_id "
            "WHERE a.user_id = ? AND COALESCE(c.asset_type, '') NOT IN "
            "      ('cash','loan','credit_card','other_liability') "
            "AND (a.account_id IS NULL OR a.account_id <= 0 OR "
            "EXISTS (SELECT 1 FROM accounts _ac JOIN ledgers _l2 ON _l2.id = _ac.ledger_id WHERE "
            "_ac.id = a.account_id AND _l2.owner_id = ?) OR "
            "NOT EXISTS (SELECT 1 FROM account_permissions _ap WHERE _ap.account_id = "
            "a.account_id AND _ap.user_id = ? AND (_ap.permission_level = 'none' OR "
            "_ap.mask_balance != 0))) "
            "ORDER BY a.current_value DESC LIMIT 15",
            (const char*[]){uid_str, uid_str, uid_str, NULL});
    }

    /* 3. 持仓数据绝对值脱敏（仅计算百分比权重，屏蔽金额与数量） */
    csilk_json_t* masked_portfolio = NULL;
    double        total_val = 0.0;
    ai_news_mask_portfolio(raw_assets, &masked_portfolio, &total_val);

    char* holdings_snapshot_str = NULL;
    char* affected_assets_str = NULL;
    if (masked_portfolio && csilk_json_array_size(masked_portfolio) > 0) {
        size_t hlen = 0;
        holdings_snapshot_str = csilk_json_serialize(masked_portfolio, &hlen);

        csilk_json_t* affected_arr = csilk_json_array();
        if (affected_arr) {
            size_t mn = csilk_json_array_size(masked_portfolio);
            for (size_t i = 0; i < mn; i++) {
                const csilk_json_t* item = csilk_json_array_get(masked_portfolio, i);
                const char*         aname = item ? csilk_json_get_string(item, "name") : NULL;
                if (aname && aname[0]) {
                    csilk_json_array_append(affected_arr, csilk_json_string_new(aname));
                }
            }
            affected_assets_str = csilk_json_serialize(affected_arr, NULL);
            csilk_json_free(affected_arr);
        }
    }

    /* 4. 构建 Prompt：仅传入宏观资讯与已脱敏的持仓百分比（动态分配防止截断） */
    const char* s_macro = macro_summary ? macro_summary : "宏观偏多震荡";
    const char* s_sector = sector_impacts ? sector_impacts : "[]";
    const char* s_holdings = (holdings_snapshot_str && holdings_snapshot_str[0])
                                 ? holdings_snapshot_str
                                 : "(无持仓数据)";
    size_t      prompt_cap = strlen(s_macro) + strlen(s_sector) + strlen(s_holdings) + 1024;
    char*       prompt = (char*)malloc(prompt_cap);
    if (!prompt) {
        if (digest) csilk_json_free(digest);
        if (raw_assets) csilk_json_free(raw_assets);
        if (masked_portfolio) csilk_json_free(masked_portfolio);
        free(holdings_snapshot_str);
        free(affected_assets_str);
        char id_str_oom[32];
        snprintf(id_str_oom, sizeof(id_str_oom), "%lld", (long long)report_id);
        csilk_db_exec_param(
            pool,
            "UPDATE ai_news_reports SET status='error', error_msg=? WHERE id=? AND user_id=?",
            (const char*[]){"内存不足", id_str_oom, uid_str, NULL});
        return -1;
    }
    snprintf(prompt,
             prompt_cap,
             "你是一位专业的个人投资顾问。请结合今日宏观资讯与板块影响，为我的当前持仓组合生成专属"
             "投资分析报告：\n\n"
             "## 今日大盘与行业主线\n%s\n\n"
             "## 板块利好/利空参考\n%s\n\n"
             "## 我的当前持仓组合配置 (已脱敏相对比重)\n%s\n\n"
             "请输出 Markdown 格式报告，包含：\n"
             "1. **对您持仓的具体影响**（逐条结合持仓标的与行业板块分析潜在利好/利空及影响程度）\n"
             "2. **仓位与操作建议**（基于当前配置比例给出调仓、止盈或防守建议）\n"
             "3. **针对性风险提示**（当前持仓最需防范的风险因子）\n\n"
             "保持专业、严谨、客观。避免给出绝对化收益保证。",
             s_macro,
             s_sector,
             s_holdings);

    if (digest) {
        csilk_json_free(digest);
    }
    if (raw_assets) {
        csilk_json_free(raw_assets);
    }
    if (masked_portfolio) {
        csilk_json_free(masked_portfolio);
    }

    ai_runtime_context_t ctx;
    ai_runtime_context_init(&ctx);
    ctx.user_id = user_id;
    ctx.session_id = 0;
    ctx.disable_tools = true;
    ctx.disable_stream = true;
    ctx.limits.max_iterations = 1;
    ctx.limits.token_budget = 16384;
    ctx.temperature = 0.3;
    ctx.max_tokens = 2048;
    if (ctx.metadata) {
        if (ledger_id > 0) {
            csilk_json_add_int(ctx.metadata, "ledger_id", ledger_id);
        }
        csilk_json_add_string(ctx.metadata, "privacy_mode", "ratio_only");
    }

    char model_used[128] = {0};
    {
        ai_config_t* acfg = ai_config_acquire();
        if (acfg && acfg->default_model[0]) {
            snprintf(ctx.model_name, sizeof(ctx.model_name), "%s", acfg->default_model);
            snprintf(model_used,
                     sizeof(model_used),
                     "%.*s",
                     (int)(sizeof(model_used) - 1),
                     acfg->default_model);
        }
        if (acfg) {
            ai_config_release(acfg);
        }
    }

    csilk_json_t* msgs = ctx.messages;
    csilk_json_t* sys = csilk_json_object();
    csilk_json_add_string(sys, "role", "system");
    csilk_json_add_string(
        sys, "content", "你是一个专业的个人投资顾问 AI。输出必须为 Markdown 格式。");
    csilk_json_array_append(msgs, sys);
    csilk_json_t* usr = csilk_json_object();
    csilk_json_add_string(usr, "role", "user");
    csilk_json_add_string(usr, "content", prompt);
    free(prompt);
    csilk_json_array_append(msgs, usr);
    ctx.messages = msgs;

    ai_trace_t*         trace = NULL;
    ai_runtime_result_t res = ai_runtime_execute(pool, &ctx, &trace);
    ai_runtime_context_free(&ctx);

    if (trace && trace->model[0]) {
        snprintf(model_used, sizeof(model_used), "%.*s", (int)(sizeof(model_used) - 1), trace->model);
    }

    char id_str[32];
    snprintf(id_str, sizeof(id_str), "%lld", (long long)report_id);
    char did_str[32];
    snprintf(did_str, sizeof(did_str), "%lld", (long long)digest_id);
    const char* snapshot_to_save = holdings_snapshot_str ? holdings_snapshot_str : "[]";
    const char* affected_to_save = affected_assets_str ? affected_assets_str : "[]";

    if (res.status.code != AI_RUNTIME_ERR_OK || !res.final_content) {
        const char* err_msg = res.status.detail[0] ? res.status.detail : res.status.message;
        csilk_db_exec_param(
            pool,
            "UPDATE ai_news_reports SET status='error', error_msg=?, holdings_snapshot=?, "
            "digest_id=? WHERE id=? AND user_id=?",
            (const char*[]){err_msg, snapshot_to_save, did_str, id_str, uid_str, NULL});
        free(res.final_content);
        free(holdings_snapshot_str);
        free(affected_assets_str);
        if (trace) {
            ai_trace_destroy(trace);
        }
        return -1;
    }

    /* 5. 更新用户报告为 done 并持久化元数据、holdings_snapshot、affected_assets 和 digest_id */
    char title_buf[128];
    snprintf(title_buf, sizeof(title_buf), "每日市场脉搏 — %s", date_str);

    char summary_buf[168];
    ai_news_build_summary(res.final_content, summary_buf, sizeof(summary_buf));

    char   cost_buf[32] = "0.0";
    double cost_val =
        (res.stats.total_cost > 0.0) ? res.stats.total_cost : (trace ? trace->cost_usd : 0.0);
    if (cost_val > 0.0) {
        snprintf(cost_buf, sizeof(cost_buf), "%.6f", cost_val);
    }

    csilk_db_exec_param(
        pool,
        "UPDATE ai_news_reports SET title=?, summary=?, analysis=?, holdings_snapshot=?, "
        "affected_assets=?, digest_id=?, model_used=?, token_cost=?, status='done' "
        "WHERE id=? AND user_id=?",
        (const char*[]){title_buf,
                        summary_buf,
                        res.final_content,
                        snapshot_to_save,
                        affected_to_save,
                        did_str,
                        model_used,
                        cost_buf,
                        id_str,
                        uid_str,
                        NULL});

    {
        char dedup_key[96];
        snprintf(dedup_key,
                 sizeof(dedup_key),
                 "market_pulse:%lld:%s",
                 (long long)(ledger_id > 0 ? ledger_id : 0),
                 date_str);
        notification_emit_cmd_t ncmd = {
            .user_id = user_id,
            .ledger_id = ledger_id,
            .category = "market_pulse",
            .severity = "info",
            .title = title_buf,
            .content = summary_buf[0] ? summary_buf : "今日市场脉搏分析报告已生成，点击查看详情。",
            .action_url = "/news",
            .dedup_key = dedup_key,
        };
        notification_usecase_emit(pool, &ncmd, NULL);
    }

    free(res.final_content);
    free(holdings_snapshot_str);
    free(affected_assets_str);
    if (trace) {
        ai_trace_destroy(trace);
    }
    return 0;
}

csilk_json_t*
ai_news_list_ledger_paged(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          int64_t          ledger_id,
                          int              limit,
                          int              offset,
                          int64_t*         out_total,
                          int*             out_has_more)
{
    if (out_has_more) {
        *out_has_more = 0;
    }
    if (out_total) {
        *out_total = 0;
    }
    if (!pool || user_id <= 0) {
        return csilk_json_array();
    }
    if (limit <= 0 || limit > 30) {
        limit = 7;
    }
    if (offset < 0) {
        offset = 0;
    }
    char uid_str[32], lid_str[32], lim_str[16], off_str[16];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
    snprintf(lim_str, sizeof(lim_str), "%d", limit);
    snprintf(off_str, sizeof(off_str), "%d", offset);

    int64_t       total = 0;
    csilk_json_t* c_rows = csilk_db_query_param_json(
        pool,
        "SELECT COUNT(*) AS cnt FROM ai_news_reports WHERE user_id=? AND (? <= 0 OR ledger_id=?)",
        (const char*[]){uid_str, lid_str, lid_str, NULL});
    if (c_rows && csilk_json_array_size(c_rows) > 0) {
        total = db_get_int(csilk_json_array_get(c_rows, 0), "cnt");
    }
    if (c_rows) {
        csilk_json_free(c_rows);
    }
    if (out_total) {
        *out_total = total;
    }

    const char*   sql = "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, "
                        "       holdings_snapshot, affected_assets, model_used, token_cost, status, "
                        "error_msg, created_at "
                        "FROM ai_news_reports WHERE user_id=? AND (? <= 0 OR ledger_id=?) "
                        "ORDER BY report_date DESC LIMIT ? OFFSET ?";
    csilk_json_t* rows = csilk_db_query_param_json(
        pool, sql, (const char*[]){uid_str, lid_str, lid_str, lim_str, off_str, NULL});

    int returned = (rows && csilk_json_is_array(rows)) ? (int)csilk_json_array_size(rows) : 0;
    if (out_has_more) {
        *out_has_more = ((int64_t)offset + (int64_t)returned < total) ? 1 : 0;
    }
    return rows ? rows : csilk_json_array();
}

csilk_json_t*
ai_news_list_ledger(csilk_db_pool_t* pool,
                    int64_t          user_id,
                    int64_t          ledger_id,
                    int              limit,
                    int              offset,
                    int*             out_has_more)
{
    return ai_news_list_ledger_paged(pool, user_id, ledger_id, limit, offset, NULL, out_has_more);
}

csilk_json_t*
ai_news_list(csilk_db_pool_t* pool, int64_t user_id, int limit, int offset, int* out_has_more)
{
    return ai_news_list_ledger(pool, user_id, 0, limit, offset, out_has_more);
}

csilk_json_t*
ai_news_get_by_date_ledger(csilk_db_pool_t* pool,
                           int64_t          user_id,
                           int64_t          ledger_id,
                           const char*      report_date)
{
    if (!pool || user_id <= 0 || !report_date || !report_date[0]) {
        return NULL;
    }
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    return csilk_db_query_param_json(
        pool,
        "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, analysis, "
        "       holdings_snapshot, affected_assets, sources, model_used, token_cost, status, "
        "error_msg, created_at "
        "FROM ai_news_reports WHERE user_id=? AND (? <= 0 OR ledger_id=?) AND report_date=? LIMIT "
        "1",
        (const char*[]){uid_str, lid_str, lid_str, report_date, NULL});
}

csilk_json_t*
ai_news_get_by_date(csilk_db_pool_t* pool, int64_t user_id, const char* report_date)
{
    return ai_news_get_by_date_ledger(pool, user_id, 0, report_date);
}

int64_t
ai_news_trigger_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id)
{
    if (!pool || user_id <= 0) {
        return -1;
    }
    int64_t resolved_lid = resolve_user_ledger_id(pool, user_id, ledger_id);
    char    date_str[32];
    get_local_date_str(date_str, sizeof(date_str));
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)resolved_lid);

    /* 插入或重置当日对应账本的 pending 记录 */
    csilk_db_exec_param(
        pool,
        "INSERT INTO ai_news_reports (user_id, ledger_id, report_date, title, status) "
        "VALUES (?, ?, ?, '正在生成今日市场脉搏…', 'pending') "
        "ON CONFLICT(user_id, ledger_id, report_date) DO UPDATE SET status='pending', error_msg=''",
        (const char*[]){uid_str, lid_str, date_str, NULL});

    csilk_json_t* row = csilk_db_query_param_json(
        pool,
        "SELECT id FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date=?",
        (const char*[]){uid_str, lid_str, date_str, NULL});

    int64_t report_id = -1;
    if (row && csilk_json_array_size(row) > 0) {
        report_id = db_get_int(csilk_json_array_get(row, 0), "id");
    }
    if (row) {
        csilk_json_free(row);
    }

    if (report_id > 0) {
        extern void ai_news_worker_track_begin(bool* out_ok);
        extern void ai_news_worker_track_end(void);
        bool        can_spawn = false;
        ai_news_worker_track_begin(&can_spawn);
        news_worker_arg_t* arg =
            can_spawn ? (news_worker_arg_t*)malloc(sizeof(news_worker_arg_t)) : NULL;
        if (arg) {
            arg->pool = pool;
            arg->user_id = user_id;
            arg->ledger_id = resolved_lid;
            arg->report_id = report_id;
            pthread_t tid;
            int       trc = pthread_create(&tid, NULL, ai_news_execute_analysis_wrapper, arg);
            if (trc == 0) {
                pthread_detach(tid);
            } else {
                ai_news_worker_track_end();
                char id_str[32];
                snprintf(id_str, sizeof(id_str), "%lld", (long long)report_id);
                csilk_db_exec_param(
                    pool,
                    "UPDATE ai_news_reports SET status='error', error_msg=? WHERE id=? AND "
                    "user_id=?",
                    (const char*[]){"worker spawn failed", id_str, uid_str, NULL});
                free(arg);
            }
        } else {
            if (can_spawn) {
                ai_news_worker_track_end();
            }
            const char* fail_reason = can_spawn ? "out of memory" : "service shutting down";
            char        id_str[32];
            snprintf(id_str, sizeof(id_str), "%lld", (long long)report_id);
            csilk_db_exec_param(
                pool,
                "UPDATE ai_news_reports SET status='error', error_msg=? WHERE id=? AND "
                "user_id=?",
                (const char*[]){fail_reason, id_str, uid_str, NULL});
        }
    }
    return report_id;
}

int64_t
ai_news_trigger(csilk_db_pool_t* pool, int64_t user_id)
{
    return ai_news_trigger_ledger(pool, user_id, 0);
}

static pthread_mutex_t s_news_worker_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_news_worker_cond = PTHREAD_COND_INITIALIZER;
static int             s_news_workers_active = 0;
static bool            s_news_shutting_down = false;
static atomic_bool     s_news_stop_requested = false;
static pthread_mutex_t s_news_tick_lock = PTHREAD_MUTEX_INITIALIZER;

static bool
ai_news_should_stop(void)
{
    if (atomic_load(&s_news_stop_requested)) {
        return true;
    }
    pthread_mutex_lock(&s_news_worker_lock);
    bool shutting = s_news_shutting_down;
    pthread_mutex_unlock(&s_news_worker_lock);
    return shutting;
}

void
ai_news_request_stop(void)
{
    atomic_store(&s_news_stop_requested, true);
}

void
ai_news_reset_stop(void)
{
    atomic_store(&s_news_stop_requested, false);
}

void
ai_news_worker_track_begin(bool* out_ok)
{
    pthread_mutex_lock(&s_news_worker_lock);
    if (s_news_shutting_down) {
        *out_ok = false;
    } else {
        s_news_workers_active++;
        *out_ok = true;
    }
    pthread_mutex_unlock(&s_news_worker_lock);
}

void
ai_news_worker_track_end(void)
{
    pthread_mutex_lock(&s_news_worker_lock);
    if (s_news_workers_active > 0) {
        s_news_workers_active--;
    }
    if (s_news_workers_active == 0) {
        pthread_cond_broadcast(&s_news_worker_cond);
    }
    pthread_mutex_unlock(&s_news_worker_lock);
}

void
ai_news_shutdown(void)
{
    atomic_store(&s_news_stop_requested, true);
    pthread_mutex_lock(&s_news_worker_lock);
    s_news_shutting_down = true;
    while (s_news_workers_active > 0) {
        pthread_cond_wait(&s_news_worker_cond, &s_news_worker_lock);
    }
    pthread_mutex_unlock(&s_news_worker_lock);
}

void*
ai_news_execute_analysis_wrapper(void* p)
{
    news_worker_arg_t* arg = (news_worker_arg_t*)p;
    if (arg) {
        ai_news_execute_analysis(
            arg->pool, arg->user_id, arg->ledger_id, arg->report_id, NULL);
        free(arg);
    }
    ai_news_worker_track_end();
    return NULL;
}

int
ai_news_delete_ledger(csilk_db_pool_t* pool,
                      int64_t          user_id,
                      int64_t          ledger_id,
                      int64_t          report_id)
{
    if (!pool || user_id <= 0 || report_id <= 0) {
        return -1;
    }
    char id_str[32], uid_str[32], lid_str[32];
    snprintf(id_str, sizeof(id_str), "%lld", (long long)report_id);
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    csilk_json_t* existing = csilk_db_query_param_json(
        pool,
        "SELECT id FROM ai_news_reports WHERE id=? AND user_id=? AND (? <= 0 OR ledger_id=?) LIMIT 1",
        (const char*[]){id_str, uid_str, lid_str, lid_str, NULL});
    if (!existing) {
        return -1;
    }
    size_t cnt = csilk_json_array_size(existing);
    csilk_json_free(existing);
    if (cnt == 0) {
        return 1;
    }

    int rc = csilk_db_exec_param(
        pool,
        "DELETE FROM ai_news_reports WHERE id=? AND user_id=? AND (? <= 0 OR ledger_id=?)",
        (const char*[]){id_str, uid_str, lid_str, lid_str, NULL});
    return (rc == 0) ? 0 : -1;
}

int
ai_news_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t report_id)
{
    return ai_news_delete_ledger(pool, user_id, 0, report_id);
}

static bool
ai_news_has_configured_provider(void)
{
    ai_config_t* cfg = ai_config_acquire();
    if (!cfg) {
        return false;
    }
    ai_provider_t* prov = ai_config_default_provider(cfg);
    if (!prov) {
        ai_config_release(cfg);
        return false;
    }
    const char* drv = ai_model_resolve_driver(prov->id, prov->base_url);
    bool        is_ollama = (drv && strcmp(drv, "ollama") == 0);
    if (is_ollama) {
        ai_config_release(cfg);
        return true;
    }
    char key_buf[512] = {0};
    bool has_key = (ai_provider_resolve_api_key(prov, key_buf, sizeof(key_buf)) == 0 &&
                    key_buf[0] != '\0');
    explicit_bzero(key_buf, sizeof(key_buf));
    ai_config_release(cfg);
    return has_key;
}

void
ai_news_scheduler_tick_ex(csilk_db_pool_t* pool, ai_news_tick_stats_t* out_stats)
{
    if (out_stats) {
        memset(out_stats, 0, sizeof(*out_stats));
    }
    if (!pool || ai_news_should_stop()) {
        return;
    }

    pthread_mutex_lock(&s_news_tick_lock);
    if (ai_news_should_stop()) {
        pthread_mutex_unlock(&s_news_tick_lock);
        return;
    }

    ai_news_tick_stats_t stats = {0};

    /* 查询所有拥有投资类持仓的目标 (user_id, ledger_id)，排除禁用用户与纯现金/负债资产 */
    csilk_json_t* targets = csilk_db_query_json(
        pool,
        "SELECT DISTINCT t.user_id, t.ledger_id "
        "FROM ("
        "    SELECT a.user_id AS user_id, "
        "           COALESCE("
        "               NULLIF(a.ledger_id, 0), "
        "               (SELECT l.id FROM ledgers l WHERE l.owner_id = a.user_id AND l.is_default = 1 LIMIT 1), "
        "               0"
        "           ) AS ledger_id "
        "    FROM assets a "
        "    INNER JOIN users u ON u.id = a.user_id AND u.disabled = 0 "
        "    LEFT JOIN categories c ON c.id = a.category_id "
        "    WHERE COALESCE(c.asset_type, '') NOT IN ('cash','loan','credit_card','other_liability') "
        "    UNION "
        "    SELECT l.owner_id AS user_id, l.id AS ledger_id "
        "    FROM assets a "
        "    INNER JOIN ledgers l ON l.id = a.ledger_id "
        "    INNER JOIN users u ON u.id = l.owner_id AND u.disabled = 0 "
        "    LEFT JOIN categories c ON c.id = a.category_id "
        "    WHERE a.ledger_id IS NOT NULL AND a.ledger_id > 0 "
        "      AND COALESCE(c.asset_type, '') NOT IN ('cash','loan','credit_card','other_liability') "
        "    UNION "
        "    SELECT lm.user_id AS user_id, lm.ledger_id AS ledger_id "
        "    FROM assets a "
        "    INNER JOIN ledger_members lm ON lm.ledger_id = a.ledger_id "
        "    INNER JOIN users u ON u.id = lm.user_id AND u.disabled = 0 "
        "    LEFT JOIN categories c ON c.id = a.category_id "
        "    WHERE a.ledger_id IS NOT NULL AND a.ledger_id > 0 "
        "      AND COALESCE(c.asset_type, '') NOT IN ('cash','loan','credit_card','other_liability')"
        ") t "
        "WHERE t.user_id > 0 "
        "ORDER BY t.user_id ASC, t.ledger_id ASC "
        "LIMIT 100");

    if (!targets || csilk_json_array_size(targets) == 0) {
        if (targets) {
            csilk_json_free(targets);
        }
        pthread_mutex_unlock(&s_news_tick_lock);
        return;
    }

    /* 阶段一：每日自动生成全站公共大盘摘要（Stage 1 全局唯一执行） */
    char date_str[32];
    get_local_date_str(date_str, sizeof(date_str));
    csilk_json_t* digest = ai_news_get_or_create_digest(pool, date_str, 0);
    if (digest) {
        csilk_json_free(digest);
    }

    /* 阶段二：串行为所有有效投资账本生成当日市场脉搏（未配置 AI 服务商则跳过，避免每日 error 卡片） */
    if (!ai_news_has_configured_provider()) {
        CSILK_LOG_W("ai_news_scheduler_tick: no configured AI provider/API key, skipping Stage 2");
    } else {
        size_t n = csilk_json_array_size(targets);
        for (size_t i = 0; i < n; i++) {
            if (ai_news_should_stop()) {
                break;
            }
            csilk_json_t* item = csilk_json_array_get(targets, i);
            int64_t       uid = db_get_int(item, "user_id");
            int64_t       lid = db_get_int(item, "ledger_id");
            if (uid <= 0) {
                continue;
            }

            char uid_str[32], lid_str[32];
            snprintf(uid_str, sizeof(uid_str), "%lld", (long long)uid);
            snprintf(lid_str, sizeof(lid_str), "%lld", (long long)lid);

            csilk_json_t* existing = csilk_db_query_param_json(
                pool,
                "SELECT id, status FROM ai_news_reports "
                "WHERE user_id=? AND ledger_id=? AND report_date=? LIMIT 1",
                (const char*[]){uid_str, lid_str, date_str, NULL});
            if (existing && csilk_json_array_size(existing) > 0) {
                csilk_json_free(existing);
                stats.skipped++;
                continue;
            }
            if (existing) {
                csilk_json_free(existing);
            }

            csilk_db_exec_param(
                pool,
                "INSERT INTO ai_news_reports (user_id, ledger_id, report_date, title, status) "
                "VALUES (?, ?, ?, '正在生成今日市场脉搏…', 'pending') "
                "ON CONFLICT(user_id, ledger_id, report_date) DO NOTHING",
                (const char*[]){uid_str, lid_str, date_str, NULL});

            csilk_json_t* inserted = csilk_db_query_param_json(
                pool,
                "SELECT id, status FROM ai_news_reports "
                "WHERE user_id=? AND ledger_id=? AND report_date=? LIMIT 1",
                (const char*[]){uid_str, lid_str, date_str, NULL});
            int64_t     report_id = -1;
            const char* st = NULL;
            if (inserted && csilk_json_array_size(inserted) > 0) {
                csilk_json_t* r0 = csilk_json_array_get(inserted, 0);
                report_id = db_get_int(r0, "id");
                st = csilk_json_get_string(r0, "status");
            }
            bool is_pending = (report_id > 0 && st && strcmp(st, "pending") == 0);
            if (inserted) {
                csilk_json_free(inserted);
            }
            if (!is_pending) {
                stats.skipped++;
                continue;
            }

            if (ai_news_execute_analysis(pool, uid, lid, report_id, date_str) == 0) {
                stats.generated++;
            } else {
                stats.failed++;
            }
        }
    }

    CSILK_LOG_I("ai_news_scheduler_tick finished (%s): generated=%d, skipped=%d, failed=%d",
                date_str,
                stats.generated,
                stats.skipped,
                stats.failed);

    if (out_stats) {
        *out_stats = stats;
    }
    csilk_json_free(targets);
    pthread_mutex_unlock(&s_news_tick_lock);
}

void
ai_news_scheduler_tick(csilk_db_pool_t* pool)
{
    ai_news_scheduler_tick_ex(pool, NULL);
}
