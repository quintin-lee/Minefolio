#include "core/scheduler/scheduler_engine_internal.h"
#include "services/ai/model/provider.h"

/**
 * @file scheduler_job_runner.c
 * @brief 定时任务执行体（在工作线程池中运行）
 *
 * 任务类型包括：AI 提示词任务（ai_prompt）、结构化报表（structured_report）、
 * 系统内置任务（system_builtin，如行情/汇率/备份/定投触发）及通用提醒。
 * 执行后统一生成 Markdown 简报，按用户推送渠道投递，并写回运行日志与下次运行时间。
 * 对 iLink 渠道，推送入队与日志完成在同一数据库事务内，防止网关提前 ACK。
 */

/**
 * @brief 按用户推送渠道配置投递通知，并回填投递状态
 *
 * 渠道未激活或类型为 "none" 时不投递，状态置 "none"。
 * - wechat_ilink：走 enqueue 钩子异步入队，状态为 "queued"/"failed"；
 * - 其他（webhook）：同步调用 wechat_push_service_send，状态为 "sent"/"failed"。
 * 错误信息写入 err_buf 供运行日志记录。
 *
 * @param pool            数据库连接池
 * @param user_id         用户 ID
 * @param log_id          运行日志 ID（用于异步推送关联）
 * @param ch              渠道配置 JSON 对象
 * @param title           通知标题
 * @param markdown_body   Markdown 正文
 * @param out_status      输出状态字符串（none/queued/sent/failed）
 * @param out_status_cap  状态缓冲区容量
 * @param err_buf         错误缓冲区
 * @param err_cap         错误缓冲区容量
 */
static void
deliver_to_user_channel(void* pool, int64_t user_id, int64_t log_id, csilk_json_t* ch,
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
        while (len > 0 && (((unsigned char)out[len] & 0xC0) == 0x80)) {
            len--;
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
void
mf_sched_run_job_task(void* arg)
{
    job_exec_context_t* ctx = (job_exec_context_t*)arg;
    if (!ctx) {
        return;
    }

    if (!ctx->pool) {
        free(ctx);
        return;
    }

    /* 1. 读取任务定义；禁用任务仅允许手动触发 */
    csilk_json_t* job = mf_scheduler_repo_job_get(ctx->pool, ctx->user_id, true, ctx->job_id);
    if (!job) {
        free(ctx);
        return;
    }

    int enabled = db_get_int(job, "enabled");
    if (!enabled && strcmp(ctx->reason, "manual_invoke") != 0) {
        csilk_json_free(job);
        free(ctx);
        return;
    }

    /* 2. 创建运行日志并开始计时 */
    int64_t log_id =
        mf_scheduler_repo_log_create(ctx->pool, ctx->job_id, ctx->user_id, ctx->reason);

    struct timespec ts_start, ts_end;
    clock_gettime(CLOCK_MONOTONIC, &ts_start);

    const char* job_name = csilk_json_get_string(job, "name");
    const char* job_type = csilk_json_get_string(job, "job_type");
    const char* payload_cfg = csilk_json_get_string(job, "payload_config");
    const char* delivery_channel = csilk_json_get_string(job, "delivery_channel");
    const char* delivery_cfg = csilk_json_get_string(job, "delivery_config");
    const char* trigger_type = csilk_json_get_string(job, "trigger_type");
    const char* trigger_cfg = csilk_json_get_string(job, "trigger_config");

    char now_str[64];
    mf_sched_get_now_str(now_str, sizeof(now_str));

    /* 3. Execute job logic and generate briefing */
    size_t md_cap = 65536;
    char*  output_markdown = (char*)malloc(md_cap);
    if (!output_markdown) {
        csilk_json_free(job);
        free(ctx);
        return;
    }
    output_markdown[0] = '\0';
    char output_summary[512];
    output_summary[0] = '\0';
    char builtin_handler[64];
    builtin_handler[0] = '\0';

    bool is_ai_job = (job_type && strcmp(job_type, "ai_prompt") == 0);
    bool ai_slot_acquired = false;
    bool ai_failed = false;
    char ai_err_msg[256];
    ai_err_msg[0] = '\0';

    if (is_ai_job) {
        for (int retry = 0; retry < 5; retry++) {
            int cur = atomic_load(mf_sched_ai_jobs_running_ptr());
            if (cur < SCHEDULER_MAX_CONCURRENT_AI_JOBS) {
                if (atomic_compare_exchange_strong(mf_sched_ai_jobs_running_ptr(), &cur, cur + 1)) {
                    ai_slot_acquired = true;
                    break;
                }
            }
            usleep(100000);
        }

        if (!ai_slot_acquired) {
            snprintf(output_markdown,
                     md_cap,
                     "### ⚠️ 任务跳过: %s\n\n"
                     "> 系统当前正有其他 AI "
                     "任务执行中。为保障调度队列核心吞吐，本次任务已自动平滑延后。\n",
                     job_name ? job_name : "定时简报");
            snprintf(output_summary,
                     sizeof(output_summary),
                     "跳过: AI 任务并发受限 (已有活跃 AI 任务运行中)");
        } else {
            const char* prompt = "";
            bool        with_holdings = true;
            bool        with_web_search = false;

            csilk_json_t* pjson = payload_cfg ? csilk_json_parse(payload_cfg) : NULL;
            if (pjson) {
                prompt = csilk_json_get_string(pjson, "prompt");
                if (csilk_json_get(pjson, "with_holdings")) {
                    with_holdings = csilk_json_get_bool(pjson, "with_holdings");
                }
                if (csilk_json_get(pjson, "with_web_search")) {
                    with_web_search = csilk_json_get_bool(pjson, "with_web_search");
                }
            }

            ai_config_t*      cfg = ai_config_acquire();
            ai_privacy_mode_t eff_mode = ai_privacy_mode_effective(
                ai_privacy_mode_from_env(),
                ai_privacy_mode_parse(cfg ? cfg->privacy_mode : NULL),
                AI_PRIVACY_FULL);

            /* 按需注入用户持仓上下文（最多 50 项，严格遵循 privacy_mode + PII 脱敏） */
            char holdings_ctx[4096];
            holdings_ctx[0] = '\0';
            if (with_holdings && ctx->user_id > 0) {
                int64_t       tot_assets = 0;
                csilk_json_t* alist = mf_ai_repo_asset_list(
                    (csilk_db_pool_t*)ctx->pool, ctx->user_id, 1, 50, NULL, &tot_assets);
                if (alist) {
                    size_t n = csilk_json_array_size(alist);
                    double total_pos = 0.0;
                    if (eff_mode == AI_PRIVACY_RATIO_ONLY) {
                        for (size_t i = 0; i < n; i++) {
                            csilk_json_t* a = csilk_json_array_get(alist, i);
                            double        v = db_get_num(a, "current_value");
                            if (v == 0.0) {
                                v = db_get_num(a, "balance");
                            }
                            if (v > 0.0) {
                                total_pos += v;
                            }
                        }
                    }

                    size_t h_offset = 0;
                    {
                        int w = snprintf(holdings_ctx + h_offset,
                                         sizeof(holdings_ctx) - h_offset,
                                         "\n\n【用户当前核心资产持仓列表（共 %zu 项）】:\n",
                                         n);
                        if (w > 0 && h_offset + (size_t)w < sizeof(holdings_ctx)) {
                            h_offset += (size_t)w;
                        } else if (w > 0) {
                            h_offset = sizeof(holdings_ctx) - 1;
                        }
                    }
                    for (size_t i = 0; i < n && h_offset + 128 < sizeof(holdings_ctx); i++) {
                        csilk_json_t* a = csilk_json_array_get(alist, i);
                        const char*   name = csilk_json_get_string(a, "name");
                        const char*   type = csilk_json_get_string(a, "asset_type");
                        const char*   ccy = csilk_json_get_string(a, "currency");
                        char          safe_name[128] = {0};
                        ai_mask_pii_text(
                            (name && name[0]) ? name : "未命名", safe_name, sizeof(safe_name));
                        double val = db_get_num(a, "current_value");
                        if (val == 0.0) {
                            val = db_get_num(a, "balance");
                        }
                        double cost = db_get_num(a, "cost_basis");

                        int w = 0;
                        if (eff_mode == AI_PRIVACY_RATIO_ONLY) {
                            double pct =
                                (total_pos > 0.0 && val > 0.0) ? (val * 100.0 / total_pos) : 0.0;
                            w = snprintf(holdings_ctx + h_offset,
                                         sizeof(holdings_ctx) - h_offset,
                                         "- %s (%s, 计价币种:%s): 持仓占比 %.1f%%\n",
                                         safe_name,
                                         type ? type : "other",
                                         ccy ? ccy : "CNY",
                                         pct);
                        } else if (eff_mode == AI_PRIVACY_QUANTIZED) {
                            double q_val = 0.0, q_cost = 0.0;
                            if (isfinite(val) && val != 0.0) {
                                double pv = pow(10.0, floor(log10(fabs(val))));
                                double av = round(fabs(val) / pv) * pv;
                                q_val = (val < 0.0) ? -av : av;
                            }
                            if (isfinite(cost) && cost != 0.0) {
                                double pc = pow(10.0, floor(log10(fabs(cost))));
                                double ac = round(fabs(cost) / pc) * pc;
                                q_cost = (cost < 0.0) ? -ac : ac;
                            }
                            w = snprintf(holdings_ctx + h_offset,
                                         sizeof(holdings_ctx) - h_offset,
                                         "- %s (%s, 计价币种:%s): 当前估值/余额 ~%.0f, 成本 ~%.0f\n",
                                         safe_name,
                                         type ? type : "other",
                                         ccy ? ccy : "CNY",
                                         q_val,
                                         q_cost);
                        } else {
                            w = snprintf(holdings_ctx + h_offset,
                                         sizeof(holdings_ctx) - h_offset,
                                         "- %s (%s, 计价币种:%s): 当前估值/余额 %.2f, 成本 %.2f\n",
                                         safe_name,
                                         type ? type : "other",
                                         ccy ? ccy : "CNY",
                                         val,
                                         cost);
                        }
                        if (w > 0 && h_offset + (size_t)w < sizeof(holdings_ctx)) {
                            h_offset += (size_t)w;
                        } else if (w > 0) {
                            h_offset = sizeof(holdings_ctx) - 1;
                            break;
                        }
                    }
                    csilk_json_free(alist);
                }
            }

            /* 调用真实 AI Runtime：构造上下文（温度 0.5、最多 8 轮迭代、32K token 预算），
             * 仅开放只读工具白名单，并保存 AI 追踪记录 */
            bool           ai_ran_ok = false;
            bool           ai_attempted = false;
            ai_provider_t* prov = cfg ? ai_config_default_provider(cfg) : NULL;
            const char*    drv = prov ? ai_model_resolve_driver(prov->id, prov->base_url) : NULL;
            bool           is_ollama = (drv && strcmp(drv, "ollama") == 0);
            if (prov && (is_ollama || prov->api_key[0] != '\0')) {
                ai_attempted = true;
                const char* model_sel =
                    (cfg->default_model[0])
                        ? cfg->default_model
                        : ((prov->models && prov->model_count > 0 && prov->models[0] &&
                            prov->models[0][0])
                               ? prov->models[0]
                               : "default");

                ai_runtime_context_t rctx;
                ai_runtime_context_init(&rctx);
                rctx.user_id = ctx->user_id;
                rctx.session_id = 0;
                csilk_json_add_string(
                    rctx.metadata, "privacy_mode", ai_privacy_mode_to_string(eff_mode));
                snprintf(rctx.provider_id, sizeof(rctx.provider_id), "%s", prov->id);
                snprintf(rctx.model_name, sizeof(rctx.model_name), "%s", model_sel);
                rctx.temperature = 0.5;
                rctx.max_tokens = 4096;
                rctx.disable_stream = true;
                rctx.limits.max_iterations = 8;
                rctx.limits.token_budget = 32768;

                /* 只读工具白名单：定时任务不允许执行写操作；关闭联网时过滤联网工具 */
                size_t                 ro_count = 0;
                const csilk_ai_tool_t* ro_tools = ai_tool_get_readonly_csilk_definitions(&ro_count);
                csilk_ai_tool_t        filtered_tools[AI_TOOL_MAX_TOOLS];
                size_t                 filtered_cnt = 0;
                for (size_t i = 0; i < ro_count && filtered_cnt < AI_TOOL_MAX_TOOLS; i++) {
                    if (!with_web_search && ro_tools[i].function.name &&
                        (strcmp(ro_tools[i].function.name, "web_search") == 0 ||
                         strcmp(ro_tools[i].function.name, "fetch_webpage") == 0)) {
                        continue;
                    }
                    filtered_tools[filtered_cnt++] = ro_tools[i];
                }
                rctx.tools = filtered_tools;
                rctx.tool_count = filtered_cnt;

                /* 构建 System Prompt 与 User Prompt（含任务名、触发源、时间与持仓） */
                csilk_json_t* sys = csilk_json_object();
                csilk_json_add_string(sys, "role", "system");
                csilk_json_add_string(
                    sys,
                    "content",
                    "你是一个资深的个人财富管理与投资研报助手。请根据用户的任务要求以"
                    "及提供的持仓上下文，"
                    "生成专业、结构严谨的 Markdown 格式投资报告或定期巡检总结。"
                    "保持分析客观中肯，重点提示风险与资产配置优化建议。输出应当包含二"
                    "级/三级 Markdown 标题、要点列表以及专业分析。");
                csilk_json_array_append(rctx.messages, sys);

                char user_prompt[8192];
                snprintf(
                    user_prompt,
                    sizeof(user_prompt),
                    "【定时调度任务名称】: %s\n"
                    "【触发源】: %s\n"
                    "【时间】: %s\n"
                    "【任务要求】:\n%s%s%s",
                    job_name ? job_name : "定时简报",
                    ctx->reason,
                    now_str,
                    (prompt && *prompt) ? prompt : "进行每日组合例行巡检并生成资产与市场异动分析",
                    holdings_ctx,
                    with_web_search
                        ? "\n\n（提示：如需最新新闻资讯，你可以调用只读搜索工具获取最新大盘资讯）"
                        : "");

                csilk_json_t* usr = csilk_json_object();
                csilk_json_add_string(usr, "role", "user");
                csilk_json_add_string(usr, "content", user_prompt);
                csilk_json_array_append(rctx.messages, usr);

                ai_trace_t*         trace = NULL;
                ai_runtime_result_t res =
                    ai_runtime_execute((csilk_db_pool_t*)ctx->pool, &rctx, &trace);
                ai_runtime_context_free(&rctx);

                if (res.status.code == 0 && res.final_content && res.final_content[0] != '\0') {
                    snprintf(output_markdown,
                             md_cap,
                             "%s\n\n---\n*由 Minefolio 自动化调度中心与 AI 智能体生成*",
                             res.final_content);
                    snprintf(output_summary,
                             sizeof(output_summary),
                             "AI 简报生成完毕 (%d tokens, 耗时: %lldms)",
                             res.stats.total_tokens,
                             (long long)res.stats.elapsed_ms);
                    ai_ran_ok = true;
                } else {
                    const char* em =
                        (res.status.message[0]) ? res.status.message : "AI 模型返回空内容";
                    if (res.status.detail[0]) {
                        snprintf(ai_err_msg, sizeof(ai_err_msg), "%.120s (%.120s)", em,
                                 res.status.detail);
                    } else {
                        snprintf(ai_err_msg, sizeof(ai_err_msg), "%s", em);
                    }
                }

                if (trace) {
                    ai_trace_destroy(trace);
                    trace = NULL;
                }

                if (res.final_content) {
                    free(res.final_content);
                }
            }
            if (cfg) {
                ai_config_release(cfg);
            }

            /* 诚实呈现失败原因或未配置状态，不再伪造成功分析结论 */
            if (!ai_ran_ok) {
                if (ai_attempted) {
                    ai_failed = true;
                    snprintf(output_markdown,
                             md_cap,
                             "### ⚠️ AI 定时任务执行失败: %s\n\n"
                             "> **触发类型**: %s | **时间**: %s\n\n"
                             "- **失败原因**: %s\n\n"
                             "#### 📋 任务指令\n%s\n\n"
                             "---\n*Minefolio 自动化调度中心*",
                             job_name ? job_name : "定时简报",
                             ctx->reason,
                             now_str,
                             ai_err_msg[0] ? ai_err_msg : "模型调用失败",
                             (prompt && *prompt) ? prompt : "每日组合例行巡检");
                    snprintf(output_summary,
                             sizeof(output_summary),
                             "AI 简报执行失败: %s",
                             ai_err_msg[0] ? ai_err_msg : "模型调用失败");
                } else {
                    snprintf(output_markdown,
                             md_cap,
                             "### ℹ️ AI 定时任务未生成分析: %s\n\n"
                             "> **触发类型**: %s | **时间**: %s\n\n"
                             "- **原因**: 未配置可用的 AI 模型服务商或 API Key，"
                             "无法生成 AI 分析内容，请前往「系统设置 → AI 配置」完成配置。\n"
                             "- **持仓上下文**: %s | **联网搜索**: %s\n\n"
                             "#### 📋 任务指令\n%s\n\n"
                             "---\n*Minefolio 自动化调度中心*",
                             job_name ? job_name : "定时简报",
                             ctx->reason,
                             now_str,
                             with_holdings ? "已启用" : "未启用",
                             with_web_search ? "已启用" : "未启用",
                             (prompt && *prompt) ? prompt : "每日组合例行巡检");
                    snprintf(output_summary,
                             sizeof(output_summary),
                             "AI 简报未生成（未配置 AI 模型）: %s",
                             (prompt && *prompt) ? prompt : "例行巡检");
                }
            }

            if (pjson) {
                csilk_json_free(pjson);
            }

            atomic_fetch_sub(mf_sched_ai_jobs_running_ptr(), 1);
        }
        /* 结构化周期报表：调用报表/持仓/收支用例输出真实数据 */
    } else if (job_type && strcmp(job_type, "structured_report") == 0) {
        int64_t eff_uid = (ctx->user_id > 0) ? ctx->user_id : db_get_int(job, "user_id");
        mf_sched_build_structured_report(ctx->pool,
                                         eff_uid,
                                         job_name,
                                         ctx->reason,
                                         now_str,
                                         payload_cfg,
                                         output_markdown,
                                         md_cap,
                                         output_summary,
                                         sizeof(output_summary));
        /* 系统内置任务：按 handler 执行并输出真实业务结果 */
    } else if (job_type && strcmp(job_type, "system_builtin") == 0) {
        const char*   handler = "";
        csilk_json_t* pjson = payload_cfg ? csilk_json_parse(payload_cfg) : NULL;
        if (pjson) {
            handler = csilk_json_get_string(pjson, "handler");
        }
        if (handler && handler[0]) {
            snprintf(builtin_handler, sizeof(builtin_handler), "%s", handler);
        }
        int64_t eff_uid = (ctx->user_id > 0) ? ctx->user_id : db_get_int(job, "user_id");
        mf_sched_build_builtin_result(ctx->pool,
                                      handler,
                                      eff_uid,
                                      ctx->reason,
                                      now_str,
                                      output_markdown,
                                      md_cap,
                                      output_summary,
                                      sizeof(output_summary));
        if (pjson) {
            csilk_json_free(pjson);
        }
    } else {
        snprintf(output_markdown,
                 md_cap,
                 "### ⏰ Minefolio 定时任务提醒: %s\n\n"
                 "> **触发时间**: %s | **触发源**: %s\n\n"
                 "任务已于调度中心顺利执行完成。\n",
                 job_name ? job_name : "定时任务",
                 now_str,
                 ctx->reason);
        snprintf(output_summary, sizeof(output_summary), "任务执行完成");
    }

    /* 4 & 5. 投递通知并完成运行日志（注意：queued 状态在入队前写入日志） */
    clock_gettime(CLOCK_MONOTONIC, &ts_end);
    int duration_ms = (int)((ts_end.tv_sec - ts_start.tv_sec) * 1000 +
                            (ts_end.tv_nsec - ts_start.tv_nsec) / 1000000);

    const char* run_status =
        (is_ai_job && !ai_slot_acquired) ? "skipped" : (ai_failed ? "failed" : "success");
    int64_t job_user_id = db_get_int(job, "user_id");
    char    notif_status[16] = "none";
    char    err_buf[256];
    err_buf[0] = '\0';
    if (ai_failed && ai_err_msg[0]) {
        snprintf(err_buf, sizeof(err_buf), "%s", ai_err_msg);
    }

    size_t      log_cap = 16384;
    char*       log_buf = (char*)malloc(log_cap);
    const char* eff_log_output = output_summary;
    if (log_buf) {
        build_log_output(output_summary, output_markdown, log_buf, log_cap);
        eff_log_output = log_buf;
    }

    bool should_deliver = (!is_ai_job || ai_slot_acquired) && delivery_channel &&
                          strcmp(delivery_channel, "silent_db") != 0;

    if (should_deliver && job_user_id == 0 && ctx->user_id == 0) {
        csilk_json_t* channels = mf_scheduler_repo_list_active_channels(ctx->pool);
        int           sync_sent = 0, sync_failed = 0, ilink_count = 0;
        size_t        nch = channels ? csilk_json_array_size(channels) : 0;
        char*         user_md = builtin_handler[0] ? (char*)malloc(md_cap) : NULL;

        /* 第一轮：同步 webhook 在数据库事务外发送，避免慢 HTTP I/O 占用数据库连接 */
        for (size_t i = 0; i < nch; ++i) {
            csilk_json_t* ch = csilk_json_array_get(channels, i);
            const char*   ct = csilk_json_get_string(ch, "channel_type");
            if (!ct || !ct[0] || strcasecmp(ct, "none") == 0) {
                continue;
            }
            if (strcasecmp(ct, "wechat_ilink") == 0) {
                ilink_count++;
                continue;
            }
            int64_t     target_uid = db_get_int(ch, "user_id");
            const char* msg_body = output_markdown;
            if (user_md &&
                mf_sched_build_builtin_user_result(
                    ctx->pool, builtin_handler, target_uid, output_markdown, user_md, md_cap)) {
                msg_body = user_md;
            }
            char st[16] = "none", ch_err[256] = {0};
            deliver_to_user_channel(ctx->pool, target_uid, log_id, ch, job_name, msg_body, st,
                                    sizeof(st), ch_err, sizeof(ch_err));
            if (strcmp(st, "sent") == 0) {
                sync_sent++;
            } else if (strcmp(st, "failed") == 0) {
                sync_failed++;
                if (!err_buf[0] && ch_err[0]) {
                    snprintf(err_buf, sizeof(err_buf), "%s", ch_err);
                }
            }
        }

        if (ilink_count > 0) {
            /* 第二轮：iLink 入队与日志完成放在同一原子事务内，防止网关提前 ACK */
            db_tx_scope_t scope = {0};
            bool          in_scope =
                (db_tx_scope_begin((csilk_db_pool_t*)ctx->pool, "sched_ilink_bc", &scope) == 0);
            bool tx_ok = false;

            if (in_scope) {
                int ilink_enqueued = 0, ilink_failed = 0;
                for (size_t i = 0; i < nch; ++i) {
                    csilk_json_t* ch = csilk_json_array_get(channels, i);
                    const char*   ct = csilk_json_get_string(ch, "channel_type");
                    if (!ct || strcasecmp(ct, "wechat_ilink") != 0) {
                        continue;
                    }
                    int64_t     target_uid = db_get_int(ch, "user_id");
                    const char* msg_body = output_markdown;
                    if (user_md && mf_sched_build_builtin_user_result(ctx->pool, builtin_handler,
                                                                      target_uid, output_markdown,
                                                                      user_md, md_cap)) {
                        msg_body = user_md;
                    }
                    char st[16] = "none", ch_err[256] = {0};
                    deliver_to_user_channel(ctx->pool, target_uid, log_id, ch, job_name, msg_body,
                                            st, sizeof(st), ch_err, sizeof(ch_err));
                    if (strcmp(st, "queued") == 0) {
                        ilink_enqueued++;
                    } else {
                        ilink_failed++;
                        if (!err_buf[0] && ch_err[0]) {
                            snprintf(err_buf, sizeof(err_buf), "%s", ch_err);
                        }
                    }
                }

                int total_fail = sync_failed + ilink_failed;
                int sc_rc = (sync_sent > 0 || total_fail > 0)
                                ? mf_scheduler_repo_log_set_sync_counts(ctx->pool, log_id,
                                                                        sync_sent, total_fail)
                                : 0;

                if (ilink_enqueued > 0) {
                    snprintf(notif_status, sizeof(notif_status), "queued");
                } else if (sync_sent > 0 && total_fail > 0) {
                    snprintf(notif_status, sizeof(notif_status), "partial");
                } else if (sync_sent > 0) {
                    snprintf(notif_status, sizeof(notif_status), "sent");
                } else if (total_fail > 0) {
                    snprintf(notif_status, sizeof(notif_status), "failed");
                }

                if (sc_rc == 0 &&
                    mf_scheduler_repo_log_complete(ctx->pool, log_id, run_status, duration_ms,
                                                   eff_log_output, err_buf, notif_status) == 0 &&
                    db_tx_scope_commit((csilk_db_pool_t*)ctx->pool, &scope) == 0) {
                    tx_ok = true;
                    if (ilink_enqueued > 0 && mf_sched_get_push_hooks()->notify_pushed) {
                        mf_sched_get_push_hooks()->notify_pushed();
                    }
                } else {
                    if (in_scope) {
                        db_tx_scope_rollback((csilk_db_pool_t*)ctx->pool, &scope);
                    }
                    if (!err_buf[0]) {
                        snprintf(err_buf, sizeof(err_buf), "提交 iLink 广播推送事务失败");
                    }
                }
            } else if (!err_buf[0]) {
                snprintf(err_buf, sizeof(err_buf), "开启 iLink 广播推送事务失败");
            }

            if (!tx_ok) {
                mf_scheduler_repo_log_complete(ctx->pool, log_id, run_status, duration_ms,
                                               eff_log_output, err_buf, "failed");
            }
        } else {
            if (sync_sent > 0 || sync_failed > 0) {
                mf_scheduler_repo_log_set_sync_counts(ctx->pool, log_id, sync_sent, sync_failed);
            }
            if (sync_sent > 0 && sync_failed > 0) {
                snprintf(notif_status, sizeof(notif_status), "partial");
            } else if (sync_sent > 0) {
                snprintf(notif_status, sizeof(notif_status), "sent");
            } else if (sync_failed > 0) {
                snprintf(notif_status, sizeof(notif_status), "failed");
            }
            mf_scheduler_repo_log_complete(ctx->pool, log_id, run_status, duration_ms,
                                           eff_log_output, err_buf, notif_status);
        }
        free(user_md);
        if (channels) {
            csilk_json_free(channels);
        }
    } else if (should_deliver && delivery_channel && strcmp(delivery_channel, "custom_webhook") == 0) {
        deliver_custom_webhook(delivery_cfg, job_name, output_markdown, notif_status,
                               sizeof(notif_status), err_buf, sizeof(err_buf));
        mf_scheduler_repo_log_complete(ctx->pool, log_id, run_status, duration_ms, eff_log_output,
                                       err_buf, notif_status);
    } else {
        csilk_json_t* ch =
            should_deliver ? mf_scheduler_repo_get_user_channel(ctx->pool, ctx->user_id) : NULL;
        const char* ct = ch ? csilk_json_get_string(ch, "channel_type") : NULL;
        bool        is_ilink =
            ch && db_get_int(ch, "is_active") == 1 && ct && strcasecmp(ct, "wechat_ilink") == 0;
        const char* error_field =
            (is_ai_job && !ai_slot_acquired) ? "ai_concurrency_limit" : err_buf;

        if (is_ilink) {
            db_tx_scope_t scope = {0};
            bool          in_scope =
                (db_tx_scope_begin((csilk_db_pool_t*)ctx->pool, "sched_ilink_tx", &scope) == 0);
            bool tx_ok = false;

            if (in_scope) {
                char st[16] = "none";
                deliver_to_user_channel(ctx->pool, ctx->user_id, log_id, ch, job_name,
                                        output_markdown, st, sizeof(st), err_buf, sizeof(err_buf));
                if (mf_scheduler_repo_log_complete(ctx->pool, log_id, run_status, duration_ms,
                                                   eff_log_output, err_buf, st) == 0 &&
                    db_tx_scope_commit((csilk_db_pool_t*)ctx->pool, &scope) == 0) {
                    tx_ok = true;
                    if (strcmp(st, "queued") == 0 && mf_sched_get_push_hooks()->notify_pushed) {
                        mf_sched_get_push_hooks()->notify_pushed();
                    }
                } else {
                    if (in_scope) {
                        db_tx_scope_rollback((csilk_db_pool_t*)ctx->pool, &scope);
                    }
                    if (!err_buf[0]) {
                        snprintf(err_buf, sizeof(err_buf), "提交 iLink 推送事务失败");
                    }
                }
            } else if (!err_buf[0]) {
                snprintf(err_buf, sizeof(err_buf), "开启 iLink 推送事务失败");
            }

            if (!tx_ok) {
                mf_scheduler_repo_log_complete(ctx->pool, log_id, run_status, duration_ms,
                                               eff_log_output, err_buf, "failed");
            }
        } else {
            if (ch) {
                deliver_to_user_channel(ctx->pool, ctx->user_id, log_id, ch, job_name,
                                        output_markdown, notif_status, sizeof(notif_status),
                                        err_buf, sizeof(err_buf));
            }
            mf_scheduler_repo_log_complete(ctx->pool, log_id, run_status, duration_ms,
                                           eff_log_output, error_field, notif_status);
        }
        if (ch) {
            csilk_json_free(ch);
        }
    }

    free(log_buf);

    /* 5.5 同步写入站内消息中心（智能默认策略）：
     * - 用户自定义任务（非 silent_db 且未跳过）：发给任务所属用户；
     * - 系统内置任务：db_auto_backup 无论成功/失败发给管理员；其余高频静默任务仅失败时告警管理员。 */
    if (mf_sched_get_push_hooks()->emit_notification && strcmp(run_status, "skipped") != 0) {
        bool is_sys_builtin = (job_type && strcmp(job_type, "system_builtin") == 0);
        char dedup_buf[64] = {0};
        if (log_id > 0) {
            snprintf(dedup_buf, sizeof(dedup_buf), "sched_log:%lld", (long long)log_id);
        }
        if (is_sys_builtin) {
            bool is_backup = (strcmp(builtin_handler, "db_auto_backup") == 0);
            bool backup_fail = (is_backup && strstr(output_summary, "失败") != NULL);
            bool is_failed = (strcmp(run_status, "failed") == 0) || backup_fail;
            if (is_backup || is_failed) {
                char ntitle[256];
                snprintf(ntitle,
                         sizeof(ntitle),
                         "%s%s",
                         (job_name && job_name[0]) ? job_name : "系统内置任务",
                         is_failed ? "执行失败" : "执行完成");
                mf_sched_get_push_hooks()->emit_notification(ctx->pool,
                                                             0,
                                                             0,
                                                             "scheduler",
                                                             is_failed ? "error" : "success",
                                                             ntitle,
                                                             output_markdown,
                                                             is_backup ? "/settings" : "/scheduler",
                                                             dedup_buf);
            }
        } else if (!delivery_channel || strcmp(delivery_channel, "silent_db") != 0) {
            int64_t target_uid = (ctx->user_id > 0) ? ctx->user_id : job_user_id;
            if (target_uid > 0) {
                bool is_failed = (strcmp(run_status, "failed") == 0);
                char ntitle[256];
                snprintf(ntitle,
                         sizeof(ntitle),
                         "%s%s",
                         (job_name && job_name[0]) ? job_name : "定时任务",
                         is_failed ? "执行失败" : "执行完成");
                mf_sched_get_push_hooks()->emit_notification(ctx->pool,
                                                             target_uid,
                                                             0,
                                                             "scheduler",
                                                             is_failed ? "error" : "success",
                                                             ntitle,
                                                             output_markdown,
                                                             "/scheduler",
                                                             dedup_buf);
            }
        }
    }

    /* 6. 计算下次运行时间并更新 scheduled_jobs 表
     * （cron_tick 触发时引擎已在抢占时算好 next_run，此处不重复计算） */
    char next_run_buf[64];
    next_run_buf[0] = '\0';
    if (trigger_type && strcmp(trigger_type, "cron") == 0 && trigger_cfg) {
        if (strcmp(ctx->reason, "cron_tick") != 0) {
            csilk_json_t* tjson = csilk_json_parse(trigger_cfg);
            if (tjson) {
                const char* cron_s = mf_sched_extract_cron_expr(tjson);
                if (cron_s && *cron_s) {
                    cron_format_next_str(cron_s, time(NULL), next_run_buf, sizeof(next_run_buf));
                }
                csilk_json_free(tjson);
            }
        }
    }

    mf_scheduler_repo_job_update_last_run(
        ctx->pool, ctx->job_id, run_status, duration_ms, next_run_buf[0] ? next_run_buf : NULL);

    csilk_json_free(job);
    free(output_markdown);
    free(ctx);
}
