#pragma once
#include "common/pool_fwd.h"

static void
deliver_to_user_channel(csilk_db_pool_t* pool, int64_t user_id, int64_t log_id, csilk_json_t* ch,
                        const char* title, const char* markdown_body, char* out_status,
                        size_t out_status_cap, char* err_buf, size_t err_cap)
{
    snprintf(out_status, out_status_cap, "none");
    if (!ch || db_get_int(ch, "is_active") != 1) {
        return;
    }
    const char* ct = csilk_json_get_string(ch, "channel_type");
    if (!ct || !ct[0] || strcasecmp(ct, "none") == 0) {
        return;
    }
    if (strcasecmp(ct, "wechat_ilink") == 0) {
        if (mf_sched_get_push_hooks()->enqueue) {
            int64_t                       push_id = 0;
            scheduler_push_enqueue_args_t args = {
                .user_id = user_id,
                .log_id = log_id,
                .kind = "scheduler",
                .title = (title && title[0]) ? title : "Minefolio 提醒",
                .content = markdown_body ? markdown_body : "",
                .ttl_sec = 1800,
                .out_push_id = &push_id,
                .err_buf = err_buf,
                .err_cap = err_cap,
            };
            snprintf(out_status, out_status_cap, "%s",
                     mf_sched_get_push_hooks()->enqueue(pool, &args) == 0 ? "queued" : "failed");
        } else {
            snprintf(out_status, out_status_cap, "failed");
        }
        return;
    }

    push_channel_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    const char* cn = csilk_json_get_string(ch, "channel_name");
    const char* wu = csilk_json_get_string(ch, "webhook_url");
    const char* sk = csilk_json_get_string(ch, "secret_key");
    snprintf(cfg.channel_type, sizeof(cfg.channel_type), "%s", ct);
    if (cn) {
        snprintf(cfg.channel_name, sizeof(cfg.channel_name), "%s", cn);
    }
    if (wu) {
        snprintf(cfg.webhook_url, sizeof(cfg.webhook_url), "%s", wu);
    }
    if (sk) {
        snprintf(cfg.secret_key, sizeof(cfg.secret_key), "%s", sk);
    }
    int prc = wechat_push_service_send(
        &cfg, (title && title[0]) ? title : "Minefolio 提醒", markdown_body, err_buf, err_cap);
    snprintf(out_status, out_status_cap, "%s", prc == 0 ? "sent" : "failed");
}

static void
build_log_output(const char* summary, const char* markdown, char* out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    out[0] = '\0';
    const char* sum = (summary && summary[0]) ? summary : "";
    const char* md = (markdown && markdown[0]) ? markdown : "";
    int         written = (sum[0] && md[0]) ? snprintf(out, cap, "%s\n\n%s", sum, md)
                                            : snprintf(out, cap, "%s", sum[0] ? sum : md);
    if (written > 0 && (size_t)written >= cap) {
        size_t len = cap - 1;
        size_t i = len;
        while (i > 0 && (((unsigned char)out[i - 1] & 0xC0) == 0x80)) {
            i--;
        }
        if (i == 0) {
            len = 0;
        } else {
            unsigned char lead = (unsigned char)out[i - 1];
            size_t        expected = 1;
            if ((lead & 0xE0) == 0xC0) {
                expected = 2;
            } else if ((lead & 0xF0) == 0xE0) {
                expected = 3;
            } else if ((lead & 0xF8) == 0xF0) {
                expected = 4;
            } else if (lead >= 0x80) {
                len = i - 1;
                expected = 0;
            }
            if (expected > 0 && len - (i - 1) < expected) {
                len = i - 1;
            }
        }
        out[len] = '\0';
    }
}

static void
deliver_custom_webhook(const char* delivery_cfg, const char* title, const char* markdown_body,
                       char* out_status, size_t out_status_cap, char* err_buf, size_t err_cap)
{
    snprintf(out_status, out_status_cap, "failed");
    if (!delivery_cfg || !delivery_cfg[0]) {
        snprintf(err_buf, err_cap, "custom_webhook missing delivery_config");
        return;
    }
    csilk_json_t* djson = csilk_json_parse(delivery_cfg);
    if (!djson) {
        snprintf(err_buf, err_cap, "custom_webhook invalid delivery_config JSON");
        return;
    }
    const char* wu = csilk_json_get_string(djson, "webhook_url");
    if (!wu || !wu[0]) {
        csilk_json_free(djson);
        snprintf(err_buf, err_cap, "custom_webhook missing webhook_url");
        return;
    }
    push_channel_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.channel_type, sizeof(cfg.channel_type), "webhook");
    snprintf(cfg.channel_name, sizeof(cfg.channel_name), "Custom Webhook");
    snprintf(cfg.webhook_url, sizeof(cfg.webhook_url), "%s", wu);
    csilk_json_free(djson);

    int prc = wechat_push_service_send(
        &cfg, (title && title[0]) ? title : "Minefolio 提醒", markdown_body, err_buf, err_cap);
    snprintf(out_status, out_status_cap, "%s", prc == 0 ? "sent" : "failed");
}

/**
 * @brief 执行一次定时任务的完整流程（线程池任务入口）
 *
 * 步骤：
 * 1. 读取任务定义；若任务已禁用且非手动触发则直接跳过；
 * 2. 创建 job_run_logs 记录，并以 CLOCK_MONOTONIC 计时；
 * 3. 根据 job_type 执行相应逻辑，生成 Markdown 简报与摘要：
 *    - ai_prompt：竞争 AI 并发槽（CAS 循环最多 5 次×100ms），注入持仓上下文，
 *      调用 AI Runtime 生成报告；无 API Key/调用失败时有降级模板兜底；
 *      无法获取并发槽则标记 skipped，不阻塞其他任务；
 *    - structured_report：生成周期报表模板；
 *    - system_builtin：按 handler 分派内置任务（行情同步、指数同步、汇率同步、
 *      定投触发、AI 快讯、MCP 进程池回收、数据库备份、主动预警汇总）；
 *    - 其他：通用提醒模板；
 * 4. 投递通知：系统级任务（user_id=0）遍历所有激活渠道，同步 webhook 在事务外
 *    发送（避免慢 HTTP 占用数据库连接），iLink 入队与日志完成在同一事务内；
 *    用户级任务只处理该用户的渠道，iLink 同样走事务保护；
 * 5. 完成运行日志（状态/耗时/摘要/错误信息/投递状态）；
 * 6. cron 任务且非 cron_tick 触发时重算下次运行时间并更新 scheduled_jobs。
 *
 * 无论哪个阶段，ctx 与动态分配的 Markdown 缓冲区都会被释放。
 *
 * @param arg job_exec_context_t* 上下文（本函数接管其所有权）
 */
