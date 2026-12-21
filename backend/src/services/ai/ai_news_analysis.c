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
int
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
        raw_assets = csilk_db_query_param_json_typed(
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
            (const csilk_db_param_t[]){db_param_i64(ledger_id),
                                       db_param_text(uid_str),
                                       db_param_text(uid_str),
                                       db_param_text(uid_str),
                                       db_param_text(uid_str),
                                       db_param_text(uid_str),
                                       csilk_db_params_end()});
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
        if (digest) {
            csilk_json_free(digest);
        }
        if (raw_assets) {
            csilk_json_free(raw_assets);
        }
        if (masked_portfolio) {
            csilk_json_free(masked_portfolio);
        }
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
    ctx.disable_stream = false;
    ctx.limits.max_iterations = 1;
    ctx.limits.timeout_ms = ai_news_stage_timeout_ms(90000);
    ctx.limits.token_budget = 16384;
    ctx.temperature = 0.3;
    ctx.max_tokens = 3072;
    ctx.cancel_token = ai_news_cancel_token();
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
        snprintf(
            model_used, sizeof(model_used), "%.*s", (int)(sizeof(model_used) - 1), trace->model);
    }

    const char* snapshot_to_save = holdings_snapshot_str ? holdings_snapshot_str : "[]";
    const char* affected_to_save = affected_assets_str ? affected_assets_str : "[]";

    if (res.status.code != AI_RUNTIME_ERR_OK || !res.final_content || !res.final_content[0]) {
        char        err_buf[512];
        const char* raw_detail = res.status.detail[0]
                                     ? res.status.detail
                                     : (res.status.message[0] ? res.status.message : "未知错误");
        if (res.status.code == AI_RUNTIME_ERR_TIMEOUT) {
            snprintf(err_buf,
                     sizeof(err_buf),
                     "AI 请求超时，请稍后重试或检查模型服务商连接（%.380s）",
                     raw_detail);
        } else if (res.status.code == AI_RUNTIME_ERR_CANCELLED) {
            snprintf(err_buf, sizeof(err_buf), "分析任务已取消（服务正在关闭或任务被中断）");
        } else if (res.status.code == AI_RUNTIME_ERR_OK) {
            snprintf(err_buf,
                     sizeof(err_buf),
                     "AI 返回内容为空（可能思考过程耗尽输出配额或模型响应异常），请重试");
        } else if (res.status.detail[0]) {
            snprintf(err_buf, sizeof(err_buf), "%s", res.status.detail);
        } else if (res.status.message[0] && strcmp(res.status.message, "OK") != 0) {
            snprintf(err_buf, sizeof(err_buf), "%s", res.status.message);
        } else {
            snprintf(err_buf, sizeof(err_buf), "AI 分析请求失败，请检查模型配置后重试");
        }
        CSILK_LOG_W("ai_news_execute_analysis failed (uid=%lld, lid=%lld, code=%d): %s",
                    (long long)user_id,
                    (long long)ledger_id,
                    (int)res.status.code,
                    err_buf);
        csilk_db_exec_param_typed(
            pool,
            "UPDATE ai_news_reports SET status='error', summary='', error_msg=?, "
            "holdings_snapshot=?, digest_id=? WHERE id=? AND user_id=?",
            (const csilk_db_param_t[]){db_param_text(err_buf),
                                       db_param_text(snapshot_to_save),
                                       db_param_i64(digest_id),
                                       db_param_i64(report_id),
                                       db_param_text(uid_str),
                                       csilk_db_params_end()});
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

    csilk_db_exec_param_typed(
        pool,
        "UPDATE ai_news_reports SET title=?, summary=?, analysis=?, holdings_snapshot=?, "
        "affected_assets=?, digest_id=?, model_used=?, token_cost=?, error_msg='', status='done' "
        "WHERE id=? AND user_id=?",
        (const csilk_db_param_t[]){db_param_text(title_buf),
                                   db_param_text(summary_buf),
                                   db_param_text(res.final_content),
                                   db_param_text(snapshot_to_save),
                                   db_param_text(affected_to_save),
                                   db_param_i64(digest_id),
                                   db_param_text(model_used),
                                   db_param_text(cost_buf),
                                   db_param_i64(report_id),
                                   db_param_text(uid_str),
                                   csilk_db_params_end()});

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
