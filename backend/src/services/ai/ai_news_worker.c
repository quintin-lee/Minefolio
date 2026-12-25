/**
 * @file ai_news_worker.c
 * @brief AI 每日金融资讯后台 worker 槽位池、生命周期控制与定时调度器。
 */
#include "services/ai/ai_news_service.h"
#include "services/ai/ai_news_service_internal.h"
#include "services/ai/model/provider.h"
#include "application/ai/config_provider.h"
#include "common/db.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MF_AI_NEWS_MAX_CONCURRENT_WORKERS 4

typedef struct {
    bool      active;
    int64_t   user_id;
    int64_t   ledger_id;
    bool      has_thread;
    bool      thread_done;
    pthread_t tid;
} news_inflight_slot_t;

static pthread_mutex_t      s_news_worker_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t       s_news_worker_cond = PTHREAD_COND_INITIALIZER;
static int                  s_news_workers_active = 0;
static bool                 s_news_shutting_down = false;
static atomic_bool          s_news_stop_requested = false;
static volatile bool        s_news_cancel_flag = false;
static pthread_mutex_t      s_news_tick_lock = PTHREAD_MUTEX_INITIALIZER;
static news_inflight_slot_t s_news_inflight[MF_AI_NEWS_MAX_CONCURRENT_WORKERS];

volatile bool*
ai_news_cancel_token(void)
{
    return &s_news_cancel_flag;
}

int64_t
ai_news_stage_timeout_ms(int64_t default_ms)
{
    const char* env = getenv("MINEFOLIO_AI_NEWS_TIMEOUT_MS");
    if (env && env[0]) {
        char* endp = NULL;
        long  v = strtol(env, &endp, 10);
        if (endp != env && *endp == '\0' && v > 0) {
            if (v < 1000L) {
                v = 1000L;
            } else if (v > 300000L) {
                v = 300000L;
            }
            return (int64_t)v;
        }
    }
    return default_ms;
}

static bool
ai_news_should_stop(void)
{
    if (atomic_load_explicit(&s_news_stop_requested, memory_order_acquire)) {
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
    atomic_store_explicit(&s_news_stop_requested, true, memory_order_release);
    __atomic_store_n(&s_news_cancel_flag, true, __ATOMIC_RELEASE);
}

void
ai_news_reset_stop(void)
{
    __atomic_store_n(&s_news_cancel_flag, false, __ATOMIC_RELEASE);
    atomic_store_explicit(&s_news_stop_requested, false, memory_order_release);
}

static size_t
reap_finished_slots_locked(pthread_t* out_tids, size_t max_out)
{
    size_t n = 0;
    for (size_t i = 0; i < MF_AI_NEWS_MAX_CONCURRENT_WORKERS; i++) {
        if (!s_news_inflight[i].active && s_news_inflight[i].has_thread &&
            s_news_inflight[i].thread_done && n < max_out) {
            out_tids[n++] = s_news_inflight[i].tid;
            s_news_inflight[i].has_thread = false;
            s_news_inflight[i].thread_done = false;
        }
    }
    return n;
}

int
ai_news_worker_try_acquire(int64_t user_id, int64_t ledger_id)
{
    pthread_t to_join[MF_AI_NEWS_MAX_CONCURRENT_WORKERS];
    pthread_mutex_lock(&s_news_worker_lock);
    size_t join_cnt = reap_finished_slots_locked(to_join, MF_AI_NEWS_MAX_CONCURRENT_WORKERS);
    pthread_mutex_unlock(&s_news_worker_lock);
    for (size_t j = 0; j < join_cnt; j++) {
        pthread_join(to_join[j], NULL);
    }

    pthread_mutex_lock(&s_news_worker_lock);
    if (s_news_shutting_down) {
        pthread_mutex_unlock(&s_news_worker_lock);
        return -1;
    }
    ssize_t free_idx = -1;
    for (size_t i = 0; i < MF_AI_NEWS_MAX_CONCURRENT_WORKERS; i++) {
        if (s_news_inflight[i].active) {
            if (s_news_inflight[i].user_id == user_id &&
                s_news_inflight[i].ledger_id == ledger_id) {
                pthread_mutex_unlock(&s_news_worker_lock);
                return 1;
            }
        } else if (!s_news_inflight[i].has_thread && free_idx < 0) {
            free_idx = (ssize_t)i;
        }
    }
    if (free_idx < 0 || s_news_workers_active >= MF_AI_NEWS_MAX_CONCURRENT_WORKERS) {
        pthread_mutex_unlock(&s_news_worker_lock);
        return -2;
    }
    s_news_inflight[free_idx].active = true;
    s_news_inflight[free_idx].user_id = user_id;
    s_news_inflight[free_idx].ledger_id = ledger_id;
    s_news_inflight[free_idx].has_thread = false;
    s_news_inflight[free_idx].thread_done = false;
    s_news_workers_active++;
    pthread_mutex_unlock(&s_news_worker_lock);
    return 0;
}

void
ai_news_worker_release(int64_t user_id, int64_t ledger_id)
{
    pthread_mutex_lock(&s_news_worker_lock);
    for (size_t i = 0; i < MF_AI_NEWS_MAX_CONCURRENT_WORKERS; i++) {
        if (s_news_inflight[i].active && s_news_inflight[i].user_id == user_id &&
            s_news_inflight[i].ledger_id == ledger_id) {
            s_news_inflight[i].active = false;
            s_news_inflight[i].user_id = 0;
            s_news_inflight[i].ledger_id = 0;
            if (s_news_inflight[i].has_thread) {
                s_news_inflight[i].thread_done = true;
            }
            break;
        }
    }
    if (s_news_workers_active > 0) {
        s_news_workers_active--;
    }
    if (s_news_workers_active == 0) {
        pthread_cond_broadcast(&s_news_worker_cond);
    }
    pthread_mutex_unlock(&s_news_worker_lock);
}

bool
ai_news_worker_submit(news_worker_arg_t* arg)
{
    /* 提交到可复用 joinable 槽位：持有 s_news_worker_lock 期间创建线程并登记 tid，
     * 防止 worker 在主线程登记前完成并触发 ai_news_worker_release() 导致槽位状态竞态与 UAF。 */
    int64_t   uid = arg->user_id;
    int64_t   lid = arg->ledger_id;
    pthread_t tid;
    pthread_mutex_lock(&s_news_worker_lock);
    int trc = pthread_create(&tid, NULL, ai_news_execute_analysis_wrapper, arg);
    if (trc != 0) {
        pthread_mutex_unlock(&s_news_worker_lock);
        free(arg);
        return false;
    }
    for (size_t i = 0; i < MF_AI_NEWS_MAX_CONCURRENT_WORKERS; i++) {
        if (s_news_inflight[i].active && s_news_inflight[i].user_id == uid &&
            s_news_inflight[i].ledger_id == lid && !s_news_inflight[i].has_thread) {
            s_news_inflight[i].tid = tid;
            s_news_inflight[i].has_thread = true;
            break;
        }
    }
    pthread_mutex_unlock(&s_news_worker_lock);
    return true;
}

void
ai_news_shutdown(void)
{
    ai_news_request_stop();
    pthread_mutex_lock(&s_news_worker_lock);
    s_news_shutting_down = true;
    pthread_mutex_unlock(&s_news_worker_lock);

    /* 统一锁序：绝不在持有 s_news_worker_lock 时请求 s_news_tick_lock，
     * 避免与 ai_news_scheduler_tick_ex() (tick_lock -> worker_lock) 形成 AB-BA 死锁。
     * 先等待在途 tick 结束（不再启动新 worker），再等待所有活跃 worker 退出并回收句柄。 */
    pthread_mutex_lock(&s_news_tick_lock);
    pthread_mutex_unlock(&s_news_tick_lock);

    pthread_mutex_lock(&s_news_worker_lock);
    while (s_news_workers_active > 0) {
        pthread_cond_wait(&s_news_worker_cond, &s_news_worker_lock);
    }

    pthread_t to_join[MF_AI_NEWS_MAX_CONCURRENT_WORKERS];
    size_t    join_count = 0;
    for (size_t i = 0; i < MF_AI_NEWS_MAX_CONCURRENT_WORKERS; i++) {
        if (s_news_inflight[i].has_thread) {
            to_join[join_count++] = s_news_inflight[i].tid;
            s_news_inflight[i].has_thread = false;
            s_news_inflight[i].thread_done = false;
        }
    }
    pthread_mutex_unlock(&s_news_worker_lock);
    /* 解锁后统一 join 所有残留可连接槽位，确定性回收线程栈与内核句柄 */
    for (size_t i = 0; i < join_count; i++) {
        pthread_join(to_join[i], NULL);
    }
}

void*
ai_news_execute_analysis_wrapper(void* p)
{
    news_worker_arg_t* arg = (news_worker_arg_t*)p;
    int64_t            uid = arg ? arg->user_id : 0;
    int64_t            lid = arg ? arg->ledger_id : 0;
    if (arg) {
        ai_news_execute_analysis(arg->pool, arg->user_id, arg->ledger_id, arg->report_id, NULL);
        free(arg);
    }
    ai_news_worker_release(uid, lid);
    return NULL;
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
    const char* drv = ai_provider_resolve_driver(prov);
    bool        is_ollama = (drv && strcmp(drv, "ollama") == 0);
    if (is_ollama) {
        ai_config_release(cfg);
        return true;
    }
    char key_buf[512] = {0};
    bool has_key =
        (ai_provider_resolve_api_key(prov, key_buf, sizeof(key_buf)) == 0 && key_buf[0] != '\0');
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
    csilk_json_t* targets =
        csilk_db_query_json(pool,
                            "SELECT DISTINCT t.user_id, t.ledger_id "
                            "FROM ("
                            "    SELECT a.user_id AS user_id, "
                            "           COALESCE("
                            "               NULLIF(a.ledger_id, 0), "
                            "               (SELECT l.id FROM ledgers l WHERE l.owner_id = "
                            "a.user_id AND l.is_default = 1 LIMIT 1), "
                            "               0"
                            "           ) AS ledger_id "
                            "    FROM assets a "
                            "    INNER JOIN users u ON u.id = a.user_id AND u.disabled = 0 "
                            "    LEFT JOIN categories c ON c.id = a.category_id "
                            "    WHERE COALESCE(c.asset_type, '') NOT IN "
                            "('cash','loan','credit_card','other_liability') "
                            "    UNION "
                            "    SELECT l.owner_id AS user_id, l.id AS ledger_id "
                            "    FROM assets a "
                            "    INNER JOIN ledgers l ON l.id = a.ledger_id "
                            "    INNER JOIN users u ON u.id = l.owner_id AND u.disabled = 0 "
                            "    LEFT JOIN categories c ON c.id = a.category_id "
                            "    WHERE a.ledger_id IS NOT NULL AND a.ledger_id > 0 "
                            "      AND COALESCE(c.asset_type, '') NOT IN "
                            "('cash','loan','credit_card','other_liability') "
                            "    UNION "
                            "    SELECT lm.user_id AS user_id, lm.ledger_id AS ledger_id "
                            "    FROM assets a "
                            "    INNER JOIN ledger_members lm ON lm.ledger_id = a.ledger_id "
                            "    INNER JOIN users u ON u.id = lm.user_id AND u.disabled = 0 "
                            "    LEFT JOIN categories c ON c.id = a.category_id "
                            "    WHERE a.ledger_id IS NOT NULL AND a.ledger_id > 0 "
                            "      AND COALESCE(c.asset_type, '') NOT IN "
                            "('cash','loan','credit_card','other_liability')"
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

            char uid_str[32];
            snprintf(uid_str, sizeof(uid_str), "%lld", (long long)uid);
            csilk_json_t* existing = csilk_db_query_param_json_typed(
                pool,
                "SELECT id, status FROM ai_news_reports "
                "WHERE user_id=? AND ledger_id=? AND report_date=? LIMIT 1",
                (const csilk_db_param_t[]){db_param_text(uid_str),
                                           db_param_i64(lid),
                                           db_param_text(date_str),
                                           csilk_db_params_end()});
            if (existing && csilk_json_array_size(existing) > 0) {
                csilk_json_free(existing);
                stats.skipped++;
                continue;
            }
            if (existing) {
                csilk_json_free(existing);
            }

            csilk_db_exec_param_typed(
                pool,
                "INSERT INTO ai_news_reports (user_id, ledger_id, report_date, title, status) "
                "VALUES (?, ?, ?, '正在生成今日市场脉搏…', 'pending') "
                "ON CONFLICT(user_id, ledger_id, report_date) DO NOTHING",
                (const csilk_db_param_t[]){db_param_text(uid_str),
                                           db_param_i64(lid),
                                           db_param_text(date_str),
                                           csilk_db_params_end()});

            csilk_json_t* inserted = csilk_db_query_param_json_typed(
                pool,
                "SELECT id, status FROM ai_news_reports "
                "WHERE user_id=? AND ledger_id=? AND report_date=? LIMIT 1",
                (const csilk_db_param_t[]){db_param_text(uid_str),
                                           db_param_i64(lid),
                                           db_param_text(date_str),
                                           csilk_db_params_end()});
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

            /* 与手动触发路径共享并发去重互斥：避免同时分析同一 (user_id, ledger_id) */
            int acq = ai_news_worker_try_acquire(uid, lid);
            if (acq != 0) {
                stats.skipped++;
                continue;
            }
            if (ai_news_execute_analysis(pool, uid, lid, report_id, date_str) == 0) {
                stats.generated++;
            } else {
                stats.failed++;
            }
            ai_news_worker_release(uid, lid);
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
