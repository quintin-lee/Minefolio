#include "common/pool_fwd.h"
#include "core/scheduler/scheduler_engine_internal.h"
#include <errno.h>

#define SCHEDULER_STOP_INFLIGHT_TIMEOUT_SEC 5

/**
 * @file scheduler_engine.c
 * @brief 定时任务调度引擎（进程内单例）
 *
 * 引擎由一个调度主循环线程加一个工作线程池组成：
 * - 主循环周期性轮询数据库中启用的 cron 任务，到达触发时间时通过
 *   job_claim_cron_run 的原子抢占投递到线程池执行（多实例部署下只有一个节点抢到）；
 * - 市场事件（异动/闭市）由事件总线回调触发同类投递；
 * - 所有共享状态受 s_engine_lock 保护，AI 任务并发数由原子计数器限制。
 */

/* 引擎全局状态（受 s_engine_lock 保护，除原子计数器外） */
static csilk_db_pool_t*                    s_db_pool = NULL;
static scheduler_worker_pool_t* s_worker_pool = NULL;
static pthread_t                s_engine_thread;
static bool                     s_engine_thread_started = false;
static pthread_mutex_t          s_engine_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t           s_engine_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t           s_inflight_cond = PTHREAD_COND_INITIALIZER;
static bool                     s_conds_monotonic_init = false;
static bool                     s_running = false;
static bool                     s_stopping = false;
static bool                     s_reload_requested = false;
static int                      s_last_sleep_sec = 60;
static atomic_int               s_ai_jobs_running = 0;
static atomic_int               s_inflight_events = 0;
static int                      s_last_inflight_event_type = 0;
static char                     s_last_inflight_event_key[64] = {0};
static int64_t                  s_events_started_total = 0;
static int64_t                  s_events_finished_total = 0;
static scheduler_push_hooks_t   s_push_hooks = {0};

static void
ensure_monotonic_conds_locked(void)
{
    if (s_conds_monotonic_init) {
        return;
    }
    pthread_condattr_t cattr;
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_destroy(&s_engine_cond);
    pthread_cond_init(&s_engine_cond, &cattr);
    pthread_cond_destroy(&s_inflight_cond);
    pthread_cond_init(&s_inflight_cond, &cattr);
    pthread_condattr_destroy(&cattr);
    s_conds_monotonic_init = true;
}

/**
 * @brief 获取已注册的推送/内置任务钩子表
 *
 * @return 指向静态钩子表的指针（表内全零表示未注册任何钩子）
 */
const scheduler_push_hooks_t*
mf_sched_get_push_hooks(void)
{
    return &s_push_hooks;
}

/**
 * @brief 返回当前运行中的 AI 任务计数器（原子量）
 *
 * job_runner 在任务开始前 +1、结束后 -1，用于全局并发上限控制。
 *
 * @return 指向原子计数器的指针
 */
atomic_int*
mf_sched_ai_jobs_running_ptr(void)
{
    return &s_ai_jobs_running;
}

/**
 * @brief 解析 SQL datetime 字符串（YYYY-MM-DD HH:MM:SS）为 time_t
 *
 * 用 sscanf 拆出 6 个整数并回填 struct tm，tm_isdst=-1 让 mktime 自动判定夏令时。
 * 格式错误或空串返回 0。
 *
 * @param s 时间字符串
 * @return 对应的 time_t；解析失败返回 0
 */
static time_t
parse_time_str(const char* s)
{
    if (!s || !*s) {
        return 0;
    }
    struct tm tm_val;
    memset(&tm_val, 0, sizeof(tm_val));
    int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
    if (sscanf(s, "%d-%d-%d %d:%d:%d", &year, &mon, &day, &hour, &min, &sec) == 6) {
        tm_val.tm_year = year - 1900;
        tm_val.tm_mon = mon - 1;
        tm_val.tm_mday = day;
        tm_val.tm_hour = hour;
        tm_val.tm_min = min;
        tm_val.tm_sec = sec;
        tm_val.tm_isdst = -1;
        return mktime(&tm_val);
    }
    return 0;
}

/**
 * @brief 获取调度主循环上次计算出的休眠秒数（用于监控/测试）
 *
 * @return 最近一次休眠时长（秒）
 */
int
scheduler_engine_get_last_sleep_sec(void)
{
    pthread_mutex_lock(&s_engine_lock);
    int sec = s_last_sleep_sec;
    pthread_mutex_unlock(&s_engine_lock);
    return sec;
}

/**
 * @brief 读取当前运行中的 AI 任务数量
 *
 * @return 正在运行的 AI 任务数
 */
int
scheduler_engine_get_ai_jobs_running(void)
{
    return atomic_load(&s_ai_jobs_running);
}

/**
 * @brief 以 SQL datetime 格式写入当前本地时间字符串
 *
 * @param buf 输出缓冲区
 * @param len 缓冲区容量
 */
void
mf_sched_get_now_str(char* buf, size_t len)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(buf, len, "%Y-%m-%d %H:%M:%S", &tm_now);
}

const char*
mf_sched_extract_cron_expr(const csilk_json_t* tjson)
{
    if (!tjson) {
        return NULL;
    }
    const char* cron_s = csilk_json_get_string(tjson, "cron");
    if (cron_s && *cron_s) {
        return cron_s;
    }
    cron_s = csilk_json_get_string(tjson, "cron_expr");
    return (cron_s && *cron_s) ? cron_s : NULL;
}

/**
 * @brief 立即把指定任务投递到工作线程池执行
 *
 * 构造 job_exec_context_t 上下文（数据库连接池、job_id、user_id、触发原因），
 * 在锁内校验引擎仍在运行且池/数据库连接有效，然后 submit 到线程池。
 * 提交失败时释放上下文，避免内存泄漏。
 *
 * @param job_id  任务 ID（须为正）
 * @param user_id 关联用户 ID
 * @param reason  触发原因（NULL 时记为 "manual_invoke"）
 * @return 0 成功提交；<0 引擎未运行、参数非法或提交失败
 */
int
scheduler_engine_trigger_job_now(int64_t job_id, int64_t user_id, const char* reason)
{
    if (job_id <= 0) {
        return -1;
    }

    job_exec_context_t* ctx = (job_exec_context_t*)malloc(sizeof(job_exec_context_t));
    if (!ctx) {
        return -1;
    }

    pthread_mutex_lock(&s_engine_lock);
    if (!s_running || !s_worker_pool || !s_db_pool) {
        pthread_mutex_unlock(&s_engine_lock);
        free(ctx);
        return -1;
    }
    ctx->pool = s_db_pool;
    ctx->job_id = job_id;
    ctx->user_id = user_id;
    snprintf(ctx->reason, sizeof(ctx->reason), "%s", reason ? reason : "manual_invoke");

    int rc = scheduler_worker_pool_submit(s_worker_pool, mf_sched_run_job_task, ctx);
    pthread_mutex_unlock(&s_engine_lock);

    if (rc != 0) {
        CSILK_LOG_W("scheduler_engine_trigger_job_now: submit failed job_id=%lld user_id=%lld "
                    "reason=%s rc=%d",
                    (long long)job_id,
                    (long long)user_id,
                    reason ? reason : "manual_invoke",
                    rc);
        free(ctx);
        return rc;
    }
    return 0;
}

/**
 * @brief 市场事件回调：筛选 trigger_config 匹配的任务并触发执行
 *
 * 查询所有 "market_event" 触发类型的启用任务，解析各自的 trigger_config：
 * - price_spike：事件为价格异动且涨跌幅 |val| >= threshold（默认 5%）时触发；
 * - market_closed：事件为市场关闭时触发。
 * 触发原因写入审计字符串（含 symbol 与涨跌幅），供任务执行日志使用。
 *
 * @param event_type 事件类型（SCHEDULER_EVENT_*）
 * @param key        事件键（symbol / market_code）
 * @param val        事件数值（涨跌幅）
 * @param user_data  未使用
 */
static void
on_market_event_received(int event_type, const char* key, double val, void* user_data)
{
    (void)user_data;

    pthread_mutex_lock(&s_engine_lock);
    csilk_db_pool_t*                    db_pool = s_running ? s_db_pool : NULL;
    scheduler_worker_pool_t* wp = s_running ? s_worker_pool : NULL;
    if (!db_pool || !wp) {
        pthread_mutex_unlock(&s_engine_lock);
        return;
    }
    atomic_fetch_add(&s_inflight_events, 1);
    s_events_started_total++;
    s_last_inflight_event_type = event_type;
    snprintf(s_last_inflight_event_key, sizeof(s_last_inflight_event_key), "%s", key ? key : "");
    pthread_mutex_unlock(&s_engine_lock);

    /* 查询所有启用的市场事件触发任务 */
    csilk_json_t* rows = scheduler_repo_list_enabled_by_trigger(db_pool, "market_event");
    if (!rows) {
        goto cleanup;
    }

    size_t count = csilk_json_array_size(rows);
    for (size_t i = 0; i < count; i++) {
        csilk_json_t* row = csilk_json_array_get(rows, i);
        int64_t       job_id = db_get_int(row, "id");
        int64_t       user_id = db_get_int(row, "user_id");
        const char*   tcfg_s = csilk_json_get_string(row, "trigger_config");

        bool should_trigger = false;
        char trigger_reason[64] = "market_event";

        if (tcfg_s && *tcfg_s) {
            csilk_json_t* cfg = csilk_json_parse(tcfg_s);
            if (cfg) {
                const char* ev_name = csilk_json_get_string(cfg, "event");
                if (event_type == SCHEDULER_EVENT_PRICE_SPIKE && ev_name &&
                    strcmp(ev_name, "price_spike") == 0) {
                    double threshold = 5.0;
                    double t = db_get_num(cfg, "threshold");
                    if (t > 0.0) {
                        threshold = t;
                    }
                    if (val >= threshold || val <= -threshold) {
                        should_trigger = true;
                        snprintf(trigger_reason,
                                 sizeof(trigger_reason),
                                 "price_spike: %s (%.2f%%)",
                                 key ? key : "",
                                 val);
                    }
                } else if (event_type == SCHEDULER_EVENT_MARKET_CLOSED && ev_name &&
                           strcmp(ev_name, "market_closed") == 0) {
                    should_trigger = true;
                    snprintf(trigger_reason,
                             sizeof(trigger_reason),
                             "market_closed: %s",
                             key ? key : "ALL");
                }
                csilk_json_free(cfg);
            }
        }

        if (should_trigger) {
            int trig_rc = scheduler_engine_trigger_job_now(job_id, user_id, trigger_reason);
            if (trig_rc != 0) {
                CSILK_LOG_W("on_market_event_received: trigger failed job_id=%lld reason=%s rc=%d",
                            (long long)job_id,
                            trigger_reason,
                            trig_rc);
            }
        }
    }

cleanup:
    if (rows) {
        csilk_json_free(rows);
    }
    pthread_mutex_lock(&s_engine_lock);
    int prev = atomic_fetch_sub(&s_inflight_events, 1);
    s_events_finished_total++;
    if (prev <= 1 || s_stopping) {
        pthread_cond_broadcast(&s_inflight_cond);
    }
    pthread_mutex_unlock(&s_engine_lock);
}

/**
 * @brief 调度主循环线程
 *
 * 每轮流程：
 * 1. 轮询数据库中 trigger_type="cron" 的启用任务：
 *    - next_run_at 为空：按 cron 表达式计算并写回首次运行时间；
 *    - 已到期：计算下次运行时间，并通过 job_claim_cron_run 原子抢占，
 *      只有抢占成功的实例才投递执行（多实例部署去重）；
 *    - 未到期：记录其时间用于计算休眠间隔。
 * 2. 调用 expire_stale 钩子清理过期推送记录。
 * 3. 动态计算休眠：取最近未来任务与当前的差值，但上限 60 秒
 *    （兼顾时钟偏差与安全）；若无任务休眠 60 秒，有待办但无精确时间休眠 1 秒。
 * 4. 在条件变量上带超时等待，可被 notify_reload / stop 立即唤醒。
 *
 * @param arg 未使用
 * @return NULL
 */
static void*
scheduler_engine_thread(void* arg)
{
    while (1) {
        pthread_mutex_lock(&s_engine_lock);
        if (!s_running) {
            pthread_mutex_unlock(&s_engine_lock);
            break;
        }
        pthread_mutex_unlock(&s_engine_lock);

        /* 1. 轮询数据库中的 cron 定时任务 */
        time_t now_sec = time(NULL);
        time_t min_future_sec = 0;
        size_t count = 0;

        csilk_db_pool_t* db_pool = NULL;
        pthread_mutex_lock(&s_engine_lock);
        if (s_running) {
            db_pool = s_db_pool;
        }
        pthread_mutex_unlock(&s_engine_lock);

        if (db_pool) {
            char now_str[64];
            mf_sched_get_now_str(now_str, sizeof(now_str));

            csilk_json_t* rows = scheduler_repo_list_enabled_by_trigger(db_pool, "cron");
            if (rows) {
                count = csilk_json_array_size(rows);
                for (size_t i = 0; i < count; i++) {
                    csilk_json_t* row = csilk_json_array_get(rows, i);
                    int64_t       job_id = db_get_int(row, "id");
                    int64_t       user_id = db_get_int(row, "user_id");
                    const char*   tcfg_s = csilk_json_get_string(row, "trigger_config");
                    const char*   next_run = csilk_json_get_string(row, "next_run_at");

                    /* next_run_at 为空或已过期时分别处理 */
                    if (!next_run || !*next_run) {
                        /* 首次运行：按 cron 表达式计算 next_run_at */
                        if (tcfg_s && *tcfg_s) {
                            csilk_json_t* tjson = csilk_json_parse(tcfg_s);
                            if (tjson) {
                                const char* cron_s = mf_sched_extract_cron_expr(tjson);
                                if (cron_s && *cron_s) {
                                    char next_buf[64];
                                    if (cron_format_next_str(
                                            cron_s, now_sec, next_buf, sizeof(next_buf)) == 0) {
                                        mf_scheduler_repo_job_init_next_run(
                                            db_pool, job_id, next_buf);
                                        time_t nb_sec = parse_time_str(next_buf);
                                        if (nb_sec > now_sec &&
                                            (min_future_sec == 0 || nb_sec < min_future_sec)) {
                                            min_future_sec = nb_sec;
                                        }
                                    }
                                }
                                csilk_json_free(tjson);
                            }
                        }
                    } else if (strcmp(next_run, now_str) <= 0) {
                        /* 已到期：计算下一次运行时间 */
                        char next_buf[64] = "";
                        if (tcfg_s && *tcfg_s) {
                            csilk_json_t* tjson = csilk_json_parse(tcfg_s);
                            if (tjson) {
                                const char* cron_s = mf_sched_extract_cron_expr(tjson);
                                if (cron_s && *cron_s) {
                                    cron_format_next_str(
                                        cron_s, now_sec, next_buf, sizeof(next_buf));
                                }
                                csilk_json_free(tjson);
                            }
                        }

                        if (next_buf[0]) {
                            time_t nb_sec = parse_time_str(next_buf);
                            if (nb_sec > now_sec &&
                                (min_future_sec == 0 || nb_sec < min_future_sec)) {
                                min_future_sec = nb_sec;
                            }
                            /* 原子抢占：只有抢占成功的实例才投递执行（多实例去重） */
                            int claimed = mf_scheduler_repo_job_claim_cron_run(
                                db_pool, job_id, next_run, next_buf);
                            if (claimed) {
                                int trig_rc =
                                    scheduler_engine_trigger_job_now(job_id, user_id, "cron_tick");
                                if (trig_rc != 0) {
                                    CSILK_LOG_E("scheduler_engine_thread: cron trigger failed "
                                                "job_id=%lld user_id=%lld rc=%d",
                                                (long long)job_id,
                                                (long long)user_id,
                                                trig_rc);
                                }
                            }
                        }
                    } else {
                        /* 未来任务：仅记录时间用于计算休眠 */
                        time_t nr_sec = parse_time_str(next_run);
                        if (nr_sec > now_sec && (min_future_sec == 0 || nr_sec < min_future_sec)) {
                            min_future_sec = nr_sec;
                        }
                    }
                }
                csilk_json_free(rows);
            }
            if (s_push_hooks.expire_stale) {
                s_push_hooks.expire_stale(db_pool);
            }
            if (s_push_hooks.memory_maintenance) {
                s_push_hooks.memory_maintenance(db_pool);
            }
        }

        /* 2. 动态计算休眠间隔（上限 60 秒，兼顾时钟偏差与安全） */
        time_t sleep_sec = 60;
        if (min_future_sec > now_sec) {
            time_t diff = min_future_sec - now_sec;
            sleep_sec = (diff < 60) ? diff : 60;
            if (sleep_sec < 1) {
                sleep_sec = 1;
            }
        } else if (count == 0) {
            sleep_sec = 60;
        } else {
            sleep_sec = 1;
        }

        pthread_mutex_lock(&s_engine_lock);
        s_last_sleep_sec = (int)sleep_sec;
        pthread_mutex_unlock(&s_engine_lock);

        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        ts.tv_sec += sleep_sec;

        pthread_mutex_lock(&s_engine_lock);
        if (s_running && !s_reload_requested) {
            pthread_cond_timedwait(&s_engine_cond, &s_engine_lock, &ts);
        }
        s_reload_requested = false;
        pthread_mutex_unlock(&s_engine_lock);
    }

    return NULL;
}

/**
 * @brief 启动调度引擎（幂等）
 *
 * 流程：重置 AI 任务计数 → 保存数据库连接池 → 通过钩子幂等播种内置任务 →
 * 创建 3 线程工作池 → 把引擎条件变量改用 CLOCK_MONOTONIC（避免系统时钟调整影响）→
 * 置运行标志 → 订阅市场事件 → 启动调度主循环线程。
 * 任一步失败都会回滚已创建的资源并返回 -1。
 *
 * @param pool 数据库连接池（void*，生命周期由调用方管理）
 * @return 0 成功（已在运行时也返回 0）；<0 启动失败
 */
int
scheduler_engine_start(csilk_db_pool_t* pool)
{
    pthread_mutex_lock(&s_engine_lock);
    ensure_monotonic_conds_locked();
    while (s_stopping) {
        pthread_cond_wait(&s_engine_cond, &s_engine_lock);
    }
    if (s_running) {
        pthread_mutex_unlock(&s_engine_lock);
        return 0;
    }

    atomic_store(&s_ai_jobs_running, 0);
    s_db_pool = pool;
    int (*seed_fn)(csilk_db_pool_t*) = s_push_hooks.seed_builtin_jobs;

    s_worker_pool = scheduler_worker_pool_create(3);
    if (!s_worker_pool) {
        s_db_pool = NULL;
        pthread_mutex_unlock(&s_engine_lock);
        return -1;
    }

    s_running = true;
    s_reload_requested = false;

    scheduler_event_subscribe(on_market_event_received, NULL);

    if (pthread_create(&s_engine_thread, NULL, scheduler_engine_thread, NULL) != 0) {
        s_running = false;
        s_engine_thread_started = false;
        scheduler_event_reset();
        scheduler_worker_pool_t* wp = s_worker_pool;
        s_worker_pool = NULL;
        s_db_pool = NULL;
        pthread_mutex_unlock(&s_engine_lock);
        if (wp) {
            scheduler_worker_pool_destroy(wp);
        }
        return -1;
    }
    s_engine_thread_started = true;
    pthread_mutex_unlock(&s_engine_lock);

    /* 幂等播种内置定时任务（移出 s_engine_lock 避免持全局锁执行阻塞 DB 写） */
    if (seed_fn) {
        (void)seed_fn(pool);
    }
    return 0;
}

/**
 * @brief 停止调度引擎并释放所有资源
 *
 * 顺序很关键：先置 s_running=false 并广播唤醒主循环，
 * 然后**先取消市场事件订阅**（防止回调访问正在销毁的工作池/数据库连接池），
 * 再 join 主循环线程、关闭工作线程池、清空数据库连接池、重置 AI 任务计数。
 * 已提交到工作池的任务会在池销毁前执行完毕。
 */
void
scheduler_engine_stop(void)
{
    pthread_mutex_lock(&s_engine_lock);
    while (s_stopping) {
        pthread_cond_wait(&s_engine_cond, &s_engine_lock);
    }
    if (!s_running) {
        pthread_mutex_unlock(&s_engine_lock);
        return;
    }
    s_stopping = true;
    s_running = false;
    bool join_engine = s_engine_thread_started;
    s_engine_thread_started = false;
    pthread_cond_broadcast(&s_engine_cond);
    pthread_mutex_unlock(&s_engine_lock);

    /* 必须先取消事件订阅，并等待所有在途事件回调退出（基于 CLOCK_MONOTONIC 超时防忙等卡死） */
    scheduler_event_reset();
    pthread_mutex_lock(&s_engine_lock);
    ensure_monotonic_conds_locked();
    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += SCHEDULER_STOP_INFLIGHT_TIMEOUT_SEC;
    while (atomic_load(&s_inflight_events) > 0) {
        int wrc = pthread_cond_timedwait(&s_inflight_cond, &s_engine_lock, &deadline);
        if (wrc == ETIMEDOUT) {
            int remaining = atomic_load(&s_inflight_events);
            if (remaining > 0) {
                CSILK_LOG_W(
                    "scheduler_engine_stop still waiting after %ds for inflight market "
                    "events: inflight=%d last_event_type=%d last_key=%s started=%lld finished=%lld",
                    SCHEDULER_STOP_INFLIGHT_TIMEOUT_SEC,
                    remaining,
                    s_last_inflight_event_type,
                    s_last_inflight_event_key[0] ? s_last_inflight_event_key : "(none)",
                    (long long)s_events_started_total,
                    (long long)s_events_finished_total);
                clock_gettime(CLOCK_MONOTONIC, &deadline);
                deadline.tv_sec += SCHEDULER_STOP_INFLIGHT_TIMEOUT_SEC;
            }
        }
    }
    pthread_mutex_unlock(&s_engine_lock);

    if (join_engine) {
        pthread_join(s_engine_thread, NULL);
    }

    pthread_mutex_lock(&s_engine_lock);
    scheduler_worker_pool_t* wp = s_worker_pool;
    s_worker_pool = NULL;
    pthread_mutex_unlock(&s_engine_lock);

    if (wp) {
        scheduler_worker_pool_destroy(wp);
    }

    pthread_mutex_lock(&s_engine_lock);
    s_db_pool = NULL;
    s_stopping = false;
    pthread_cond_broadcast(&s_engine_cond);
    pthread_mutex_unlock(&s_engine_lock);

    atomic_store(&s_ai_jobs_running, 0);
}

/**
 * @brief 查询引擎是否处于运行状态
 *
 * @return true 表示引擎已启动且未停止
 */
bool
scheduler_engine_is_running(void)
{
    pthread_mutex_lock(&s_engine_lock);
    bool r = s_running;
    pthread_mutex_unlock(&s_engine_lock);
    return r;
}

/**
 * @brief 通知调度主循环立即重新轮询（打断当前休眠）
 *
 * 设置 reload 标志并广播条件变量；主循环醒来后会清除该标志。
 * 用于任务列表变更后即时生效。
 */
void
scheduler_engine_notify_reload(void)
{
    pthread_mutex_lock(&s_engine_lock);
    s_reload_requested = true;
    pthread_cond_broadcast(&s_engine_cond);
    pthread_mutex_unlock(&s_engine_lock);
}

/**
 * @brief 注册推送/内置任务钩子表
 *
 * 整体拷贝钩子结构体到静态存储区。需要在 scheduler_engine_start() 之前调用，
 * 以便启动时执行 seed_builtin_jobs 等钩子。传入 NULL 时忽略。
 *
 * @param hooks 钩子表指针
 */
void
scheduler_engine_register_push_hooks(const scheduler_push_hooks_t* hooks)
{
    if (!hooks) {
        return;
    }
    s_push_hooks = *hooks;
}
