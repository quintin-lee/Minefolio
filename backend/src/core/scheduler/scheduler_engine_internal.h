#pragma once

#include "core/scheduler/scheduler_engine.h"
#include "core/scheduler/cron_parser.h"
#include "core/scheduler/scheduler_events.h"
#include "core/scheduler/scheduler_worker_pool.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/scheduler_repo_impl.h"
#include "services/notification/wechat_push_service.h"
#include "application/market/usecases.h"
#include "services/market/market_scheduler.h"
#include "services/market/quote_engine.h"
#include "services/market/exchange_rate_service.h"
#include "services/ai/ai_news_service.h"
#include "services/ai/tools/mcp/mcp_stdio_pool.h"
#include "application/ai/config_provider.h"
#include "services/ai/runtime/loop.h"
#include "services/ai/runtime/context.h"
#include "services/ai/tools/mask.h"
#include "services/ai/tools/registry.h"
#include <math.h>
#include "services/ai/memory/memory.h"
#include "services/ai/trace/trace.h"
#include "infrastructure/repositories/ai_trace_repo_impl.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/database/db_backup.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

/**
 * @file scheduler_engine_internal.h
 * @brief 调度引擎内部共享声明（engine / job_runner 之间互用）
 *
 * 该文件汇总了定时任务执行链路所需的全局依赖：数据库连接池类型、
 * 推送钩子、市场数据服务、AI 运行时及各类仓储接口。对外仅暴露少量
 * 供 job_runner 使用的辅助函数与执行上下文结构。
 */

/** AI 任务并发上限（串行执行，避免因并发运行导致上下文/账单错乱） */
#define SCHEDULER_MAX_CONCURRENT_AI_JOBS 1

/**
 * @brief 投递到工作线程的 AI 任务执行上下文
 *
 * 注意：arg 指针由提交方保证生命周期；reason 记录触发原因（如 "cron" / "manual"），
 * 用于审计与日志。
 */
typedef struct {
    csilk_db_pool_t*   pool;       /**< 数据库连接池 */
    int64_t job_id;     /**< 定时任务 ID */
    int64_t user_id;    /**< 关联用户 ID */
    char    reason[64]; /**< 触发原因 */
} job_exec_context_t;

/** 以可移植的 SQL datetime 格式写入当前时间字符串 */
void mf_sched_get_now_str(char* buf, size_t len);
/** 从 trigger_config JSON 提取 cron 表达式（优先读取 "cron"，兼容旧字段 "cron_expr"） */
const char* mf_sched_extract_cron_expr(const csilk_json_t* tjson);
/** 获取推送钩子表（微信推送等），未配置时返回 NULL */
const scheduler_push_hooks_t* mf_sched_get_push_hooks(void);
/** 返回当前正在运行的 AI 任务计数器（原子量），用于并发控制 */
atomic_int* mf_sched_ai_jobs_running_ptr(void);
/** AI 任务入口：由线程池工作线程调用，完整执行一次定时任务 */
void mf_sched_run_job_task(void* arg);

/** 构建结构化周期报表的真实 Markdown 内容与摘要（读取持仓总览、前十大持仓、本月/近7日收支） */
void mf_sched_build_structured_report(csilk_db_pool_t*       pool,
                                      int64_t     user_id,
                                      const char* job_name,
                                      const char* trigger_reason,
                                      const char* now_str,
                                      const char* payload_cfg,
                                      char*       out_md,
                                      size_t      md_cap,
                                      char*       out_summary,
                                      size_t      summary_cap);

/** 执行系统内置 handler 并输出包含真实业务结果的 Markdown 内容与摘要 */
void mf_sched_build_builtin_result(csilk_db_pool_t*       pool,
                                   const char* handler,
                                   int64_t     user_id,
                                   const char* trigger_reason,
                                   const char* now_str,
                                   char*       out_md,
                                   size_t      md_cap,
                                   char*       out_summary,
                                   size_t      summary_cap);

/** 为系统级广播任务中的单个接收用户生成租户隔离的明细附注（如行情同步/定投计划）；返回 true 表示已写入 out_md */
bool mf_sched_build_builtin_user_result(csilk_db_pool_t*       pool,
                                        const char* handler,
                                        int64_t     target_user_id,
                                        const char* base_markdown,
                                        char*       out_md,
                                        size_t      md_cap);

/** 从数据库读取全球大盘指数并追加为 Markdown 表格与摘要（纯 DB 读取，供测试与内置任务复用） */
int mf_sched_format_indices_markdown(csilk_db_pool_t*       pool,
                                     const char* trigger_reason,
                                     const char* now_str,
                                     int         synced_hint,
                                     char*       out_md,
                                     size_t      md_cap,
                                     char*       out_summary,
                                     size_t      summary_cap);

/** 从数据库/缓存读取实时外汇牌价并追加为 Markdown 表格与摘要（纯只读，供测试与内置任务复用） */
int mf_sched_format_forex_markdown(csilk_db_pool_t*       pool,
                                   const char* trigger_reason,
                                   const char* now_str,
                                   char*       out_md,
                                   size_t      md_cap,
                                   char*       out_summary,
                                   size_t      summary_cap);
