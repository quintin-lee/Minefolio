#pragma once
#include "common/pool_fwd.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @file scheduler_engine.h
 * @brief 后台定时任务引擎的公共接口与推送钩子定义
 *
 * 引擎负责周期性轮询 cron 任务、响应市场事件，并把任务投递到工作线程池执行。
 * 它本身不直接依赖具体推送实现，而是通过 scheduler_push_hooks_t 注入，
 * 以解耦 core/scheduler 与上层服务。
 */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief iLink 推送入队参数
 */
typedef struct {
    int64_t     user_id;     /**< 目标用户 ID */
    int64_t     log_id;      /**< 关联的运行日志 ID（用于幂等/追踪） */
    const char* kind;        /**< 推送种类："scheduler" 或 "test" */
    const char* title;       /**< 通知标题 */
    const char* content;     /**< Markdown 正文 */
    int64_t     ttl_sec;     /**< 消息有效期（秒） */
    int64_t*    out_push_id; /**< 输出推送记录 ID（可选，可传 NULL） */
    char*       err_buf;     /**< 错误缓冲区 */
    size_t      err_cap;     /**< 错误缓冲区容量 */
} scheduler_push_enqueue_args_t;

/**
 * @brief 引擎可注入的推送/内置任务钩子表
 *
 * 全部由上层服务注册；未注册的钩子（NULL）在引擎中会跳过对应能力。
 */
typedef struct {
    /** 把推送消息写入 iLink outbox（替代 im_push_usecase_enqueue） */
    int (*enqueue)(csilk_db_pool_t* pool, const scheduler_push_enqueue_args_t* args);
    /** 清理过期 outbox 记录（替代 im_push_usecase_expire_stale） */
    int (*expire_stale)(csilk_db_pool_t* pool);
    /** 幂等播种系统内置定时任务（替代 scheduler_usecase_seed_builtin_jobs） */
    int (*seed_builtin_jobs)(csilk_db_pool_t* pool);
    /** 执行每日 AI 主动财务预警 IM 汇总推送 */
    int (*run_insight_digest)(csilk_db_pool_t* pool);
    /** outbox 提交后通知长轮询网关等待者 */
    void (*notify_pushed)(void);
    /** 发射站内消息（user_id>0 发给指定用户；user_id<=0 发给所有活跃管理员） */
    int (*emit_notification)(csilk_db_pool_t*       pool,
                             int64_t     user_id,
                             int64_t     ledger_id,
                             const char* category,
                             const char* severity,
                             const char* title,
                             const char* content,
                             const char* action_url,
                             const char* dedup_key);
    /** 长期记忆周期维护（过期自动归档 + Outbox 异步同步驱动） */
    int (*memory_maintenance)(csilk_db_pool_t* pool);
} scheduler_push_hooks_t;

/**
 * @brief 注册推送投递钩子（必须在 scheduler_engine_start() 之前调用）
 *
 * 传 NULL 时引擎以「仅 webhook」模式运行，不支持 iLink 推送。
 *
 * @param hooks 钩子表指针
 */
void scheduler_engine_register_push_hooks(const scheduler_push_hooks_t* hooks);

/**
 * @brief 启动后台调度引擎（创建工作线程池与定时循环线程，幂等）
 *
 * @param pool 数据库连接池
 * @return 0 成功；<0 启动失败
 */
int scheduler_engine_start(csilk_db_pool_t* pool);

/**
 * @brief 优雅停止调度引擎，等待正在执行的任务结束并释放资源
 */
void scheduler_engine_stop(void);

/**
 * @brief 查询引擎当前是否处于运行状态
 *
 * @return true 表示引擎已启动且未停止
 */
bool scheduler_engine_is_running(void);

/**
 * @brief 立即把指定任务投递到工作线程池执行（手动触发或事件驱动）
 *
 * @param job_id  任务 ID
 * @param user_id 关联用户 ID（系统级任务传 0）
 * @param reason  触发原因（如 "manual_invoke"/"cron_tick"/"price_spike: ..."）
 * @return 0 成功提交；<0 引擎未运行或参数/提交失败
 */
int scheduler_engine_trigger_job_now(int64_t job_id, int64_t user_id, const char* reason);

/**
 * @brief 通知引擎任务列表已变更，需立即重新计算调度（唤醒主循环）
 */
void scheduler_engine_notify_reload(void);

/**
 * @brief 获取上一轮调度循环计算出的休眠秒数
 *
 * @return 休眠时长（秒）
 */
int scheduler_engine_get_last_sleep_sec(void);

/**
 * @brief 获取当前并发运行的 AI 定时任务数
 *
 * @return 正在运行的 AI 任务数
 */
int scheduler_engine_get_ai_jobs_running(void);

#ifdef __cplusplus
}
#endif
