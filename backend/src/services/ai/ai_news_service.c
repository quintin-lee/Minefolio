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

#include "services/ai/ai_news_service_internal.h"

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
    int64_t       total = 0;
    csilk_json_t* c_rows = NULL;
    if (ledger_id > 0) {
        c_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT COUNT(*) AS cnt FROM ai_news_reports WHERE user_id=? AND ledger_id=?",
            (const csilk_db_param_t[]){
                db_param_i64(user_id), db_param_i64(ledger_id), csilk_db_params_end()});
    } else {
        c_rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT COUNT(*) AS cnt FROM ai_news_reports WHERE user_id=?",
            (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    }
    if (c_rows && csilk_json_array_size(c_rows) > 0) {
        total = db_get_int(csilk_json_array_get(c_rows, 0), "cnt");
    }
    if (c_rows) {
        csilk_json_free(c_rows);
    }
    if (out_total) {
        *out_total = total;
    }

    csilk_json_t* rows = NULL;
    if (ledger_id > 0) {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, "
            "       holdings_snapshot, affected_assets, model_used, token_cost, status, "
            "error_msg, created_at "
            "FROM ai_news_reports WHERE user_id=? AND ledger_id=? "
            "ORDER BY report_date DESC LIMIT ? OFFSET ?",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       db_param_i64(limit),
                                       db_param_i64(offset),
                                       csilk_db_params_end()});
    } else {
        rows = csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, "
            "       holdings_snapshot, affected_assets, model_used, token_cost, status, "
            "error_msg, created_at "
            "FROM ai_news_reports WHERE user_id=? "
            "ORDER BY report_date DESC LIMIT ? OFFSET ?",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(limit),
                                       db_param_i64(offset),
                                       csilk_db_params_end()});
    }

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
    if (ledger_id > 0) {
        return csilk_db_query_param_json_typed(
            pool,
            "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, analysis, "
            "       holdings_snapshot, affected_assets, sources, model_used, token_cost, status, "
            "error_msg, created_at "
            "FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date=? LIMIT 1",
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       db_param_text(report_date),
                                       csilk_db_params_end()});
    }
    return csilk_db_query_param_json_typed(
        pool,
        "SELECT id, user_id, ledger_id, report_date, digest_id, title, summary, analysis, "
        "       holdings_snapshot, affected_assets, sources, model_used, token_cost, status, "
        "error_msg, created_at "
        "FROM ai_news_reports WHERE user_id=? AND report_date=? LIMIT 1",
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(report_date), csilk_db_params_end()});
}

csilk_json_t*
ai_news_get_by_date(csilk_db_pool_t* pool, int64_t user_id, const char* report_date)
{
    return ai_news_get_by_date_ledger(pool, user_id, 0, report_date);
}

/* 前向声明：ai_news_worker_submit 定义在 worker pool 基础设施之后 */
static bool ai_news_worker_submit(news_worker_arg_t* arg);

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
    int acq = ai_news_worker_try_acquire(user_id, resolved_lid);
    if (acq == -1) {
        return -1;
    }
    if (acq == -2) {
        return -2;
    }
    if (acq == 1) {
        csilk_json_t* existing = csilk_db_query_param_json_typed(
            pool,
            "SELECT id FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date=?",
            (const csilk_db_param_t[]){db_param_text(uid_str),
                                       db_param_i64(resolved_lid),
                                       db_param_text(date_str),
                                       csilk_db_params_end()});
        int64_t existing_id = -1;
        if (existing && csilk_json_array_size(existing) > 0) {
            existing_id = db_get_int(csilk_json_array_get(existing, 0), "id");
        }
        if (existing) {
            csilk_json_free(existing);
        }
        return (existing_id > 0) ? existing_id : -3;
    }

    /* 插入或重置当日对应账本的 pending 记录 */
    csilk_db_exec_param_typed(
        pool,
        "INSERT INTO ai_news_reports (user_id, ledger_id, report_date, title, status) "
        "VALUES (?, ?, ?, '正在生成今日市场脉搏…', 'pending') "
        "ON CONFLICT(user_id, ledger_id, report_date) DO UPDATE SET "
        "title='正在生成今日市场脉搏…', summary='', status='pending', error_msg='', "
        "created_at=CURRENT_TIMESTAMP",
        (const csilk_db_param_t[]){db_param_text(uid_str),
                                   db_param_i64(resolved_lid),
                                   db_param_text(date_str),
                                   csilk_db_params_end()});

    csilk_json_t* row = csilk_db_query_param_json_typed(
        pool,
        "SELECT id FROM ai_news_reports WHERE user_id=? AND ledger_id=? AND report_date=?",
        (const csilk_db_param_t[]){db_param_text(uid_str),
                                   db_param_i64(resolved_lid),
                                   db_param_text(date_str),
                                   csilk_db_params_end()});

    int64_t report_id = -1;
    if (row && csilk_json_array_size(row) > 0) {
        report_id = db_get_int(csilk_json_array_get(row, 0), "id");
    }
    if (row) {
        csilk_json_free(row);
    }

    if (report_id > 0) {
        news_worker_arg_t* arg = (news_worker_arg_t*)malloc(sizeof(news_worker_arg_t));
        if (arg) {
            arg->pool = pool;
            arg->user_id = user_id;
            arg->ledger_id = resolved_lid;
            arg->report_id = report_id;
            if (!ai_news_worker_submit(arg)) {
                /* ai_news_worker_submit 失败时不内部 release，仅由此处单点释放并发槽位 */
                ai_news_worker_release(user_id, resolved_lid);
                char id_str[32];
                snprintf(id_str, sizeof(id_str), "%lld", (long long)report_id);
                csilk_db_exec_param(
                    pool,
                    "UPDATE ai_news_reports SET status='error', error_msg=? WHERE id=? AND "
                    "user_id=?",
                    (const char*[]){"worker pool full or shutting down", id_str, uid_str, NULL});
            }
        } else {
            ai_news_worker_release(user_id, resolved_lid);
            char id_str[32];
            snprintf(id_str, sizeof(id_str), "%lld", (long long)report_id);
            csilk_db_exec_param(
                pool,
                "UPDATE ai_news_reports SET status='error', error_msg=? WHERE id=? AND "
                "user_id=?",
                (const char*[]){"out of memory", id_str, uid_str, NULL});
        }
    } else {
        ai_news_worker_release(user_id, resolved_lid);
    }
    return report_id;
}

int64_t
ai_news_trigger(csilk_db_pool_t* pool, int64_t user_id)
{
    return ai_news_trigger_ledger(pool, user_id, 0);
}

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
    s_news_cancel_flag = true;
    atomic_store(&s_news_stop_requested, true);
}

void
ai_news_reset_stop(void)
{
    s_news_cancel_flag = false;
    atomic_store(&s_news_stop_requested, false);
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

static bool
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
    s_news_cancel_flag = true;
    atomic_store(&s_news_stop_requested, true);
    pthread_mutex_lock(&s_news_worker_lock);
    s_news_shutting_down = true;
    while (s_news_workers_active > 0) {
        pthread_cond_wait(&s_news_worker_cond, &s_news_worker_lock);
    }
    /* 同步等待调度器 tick 锁空闲，确保没有正在执行的 tick 跨线程写共享 SQLite 池 */
    pthread_mutex_lock(&s_news_tick_lock);
    pthread_mutex_unlock(&s_news_tick_lock);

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

int
ai_news_delete_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t report_id)
{
    if (!pool || user_id <= 0 || report_id <= 0) {
        return -1;
    }
    csilk_json_t* existing = NULL;
    if (ledger_id > 0) {
        existing = csilk_db_query_param_json_typed(
            pool,
            "SELECT id FROM ai_news_reports WHERE id=? AND user_id=? AND ledger_id=? LIMIT 1",
            (const csilk_db_param_t[]){db_param_i64(report_id),
                                       db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       csilk_db_params_end()});
    } else {
        existing = csilk_db_query_param_json_typed(
            pool,
            "SELECT id FROM ai_news_reports WHERE id=? AND user_id=? LIMIT 1",
            (const csilk_db_param_t[]){
                db_param_i64(report_id), db_param_i64(user_id), csilk_db_params_end()});
    }
    if (!existing) {
        return -1;
    }
    size_t cnt = csilk_json_array_size(existing);
    csilk_json_free(existing);
    if (cnt == 0) {
        return 1;
    }

    int rc = 0;
    if (ledger_id > 0) {
        rc = csilk_db_exec_param_typed(
            pool,
            "DELETE FROM ai_news_reports WHERE id=? AND user_id=? AND ledger_id=?",
            (const csilk_db_param_t[]){db_param_i64(report_id),
                                       db_param_i64(user_id),
                                       db_param_i64(ledger_id),
                                       csilk_db_params_end()});
    } else {
        rc = csilk_db_exec_param_typed(pool,
                                       "DELETE FROM ai_news_reports WHERE id=? AND user_id=?",
                                       (const csilk_db_param_t[]){db_param_i64(report_id),
                                                                  db_param_i64(user_id),
                                                                  csilk_db_params_end()});
    }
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

int
ai_news_recover_stale_pending(csilk_db_pool_t* pool)
{
    if (!pool) {
        return -1;
    }
    static const char sql[] =
        "UPDATE ai_news_reports SET status='error', error_msg=? WHERE status='pending'";
    static const char msg[] = "上次分析因服务中断未能完成，请点击「立即生成」重试";
    csilk_stmt_t* stmt = NULL;
    if (csilk_stmt_prepare(pool, sql, &stmt) != 0 || !stmt) {
        return -1;
    }
    if (csilk_stmt_bind_text(stmt, 1, msg) != 0) {
        csilk_stmt_close(stmt);
        return -1;
    }
    int64_t affected = 0;
    int     rc = csilk_stmt_execute(stmt, &affected);
    csilk_stmt_close(stmt);
    if (rc != 0) {
        return -1;
    }
    if (affected > 0) {
        CSILK_LOG_W("ai_news_recover_stale_pending: recovered %lld stale pending report(s)",
                    (long long)affected);
    }
    return (int)affected;
}
