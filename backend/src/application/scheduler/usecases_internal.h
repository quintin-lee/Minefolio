#pragma once
#include "common/pool_fwd.h"

#include <stdatomic.h>

#define SCHEDULER_LOG_PRUNE_INTERVAL_SEC 3600
static _Atomic int64_t s_last_log_prune_ts = 0;

static void
get_today_start_str(char* buf, size_t len)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    gmtime_r(&now, &tm_now);
    strftime(buf, len, "%Y-%m-%d 00:00:00", &tm_now);
}

int
scheduler_engine_enqueue_hook(csilk_db_pool_t* pool, const scheduler_push_enqueue_args_t* args)
{
    int64_t push_id = 0;
    return im_push_usecase_enqueue(pool,
                                   args->user_id,
                                   args->log_id,
                                   args->kind,
                                   args->title,
                                   args->content,
                                   args->ttl_sec,
                                   &push_id,
                                   args->err_buf,
                                   args->err_cap);
}

int
scheduler_usecase_prune_old_logs(csilk_db_pool_t* pool)
{
    if (!pool) {
        return -1;
    }
    int64_t now = (int64_t)time(NULL);
    int64_t prev = atomic_load_explicit(&s_last_log_prune_ts, memory_order_acquire);
    if (prev > 0 && (now - prev) < SCHEDULER_LOG_PRUNE_INTERVAL_SEC) {
        return 0;
    }
    if (!atomic_compare_exchange_strong_explicit(
            &s_last_log_prune_ts, &prev, now, memory_order_acq_rel, memory_order_acquire)) {
        return 0;
    }
    return mf_scheduler_repo_log_prune(pool, 0);
}

int
scheduler_engine_expire_stale_hook(csilk_db_pool_t* pool)
{
    (void)sync_usecase_prune_tombstones(pool);
    (void)scheduler_usecase_prune_old_logs(pool);
    return im_push_usecase_expire_stale(pool);
}

int
scheduler_engine_seed_builtin_hook(csilk_db_pool_t* pool)
{
    return scheduler_usecase_seed_builtin_jobs(pool);
}

static int
insight_digest_push_adapter(
    csilk_db_pool_t* pool, int64_t user_id, const char* title, const char* content, void* udata)
{
    (void)udata;
    int64_t push_id = 0;
    char    err[256] = {0};
    return im_push_usecase_enqueue(
        pool, user_id, 0, "scheduler", title, content, 86400, &push_id, err, sizeof(err));
}

int
scheduler_engine_insight_digest_hook(csilk_db_pool_t* pool)
{
    return insight_usecase_run_daily_digest(pool, insight_digest_push_adapter, NULL);
}

static void
scheduler_engine_notify_pushed_hook(void)
{
    im_push_usecase_notify_wakeup(0);
}

static int
scheduler_engine_emit_notification_hook(csilk_db_pool_t*       pool,
                                        int64_t     user_id,
                                        int64_t     ledger_id,
                                        const char* category,
                                        const char* severity,
                                        const char* title,
                                        const char* content,
                                        const char* action_url,
                                        const char* dedup_key)
{
    notification_emit_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .category = category,
        .severity = severity,
        .title = title,
        .content = content,
        .action_url = action_url,
        .dedup_key = dedup_key,
    };
    if (user_id > 0) {
        return notification_usecase_emit(pool, &cmd, NULL);
    }
    return notification_usecase_emit_admins(pool, &cmd);
}

static int
scheduler_engine_memory_maintenance_hook(csilk_db_pool_t* pool)
{
    return ai_memory_sync_maintenance(pool);
}

void
scheduler_application_register_push_hooks(void)
{
    static const scheduler_push_hooks_t hooks = {
        .enqueue = scheduler_engine_enqueue_hook,
        .expire_stale = scheduler_engine_expire_stale_hook,
        .seed_builtin_jobs = scheduler_engine_seed_builtin_hook,
        .run_insight_digest = scheduler_engine_insight_digest_hook,
        .notify_pushed = scheduler_engine_notify_pushed_hook,
        .emit_notification = scheduler_engine_emit_notification_hook,
        .memory_maintenance = scheduler_engine_memory_maintenance_hook,
    };
    scheduler_engine_register_push_hooks(&hooks);
}
static void
get_now_str(char* buf, size_t len)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(buf, len, "%Y-%m-%d %H:%M:%S", &tm_now);
}

int
scheduler_usecase_dashboard(csilk_db_pool_t* pool, int64_t user_id, bool is_admin, csilk_json_t** out_resp)
{
    if (!pool || !out_resp) {
        return -1;
    }
    char today_start[64], now_str[64];
    get_today_start_str(today_start, sizeof(today_start));
    get_now_str(now_str, sizeof(now_str));

    /* 1. Active jobs count */
    int64_t active_jobs = scheduler_repo_count_active(pool, user_id);

    /* 2. Today's run count */
    int64_t today_runs = scheduler_repo_count_runs_today(pool, user_id, today_start);

    /* 3. Nearest next run job */
    char next_job_name[128] = "";
    char next_job_time[64] = "";
    scheduler_repo_get_next_run(pool,
                                user_id,
                                now_str,
                                next_job_name,
                                sizeof(next_job_name),
                                next_job_time,
                                sizeof(next_job_time));

    /* 4. Notification channel status */
    csilk_json_t* ch = mf_scheduler_repo_get_user_channel(pool, user_id);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "active_jobs", (double)active_jobs);
    csilk_json_add_number(resp, "today_runs", (double)today_runs);

    csilk_json_t* next_obj = csilk_json_object();
    csilk_json_add_string(next_obj, "name", next_job_name);
    csilk_json_add_string(next_obj, "next_run_at", next_job_time);
    csilk_json_add_object(resp, "next_run_job", next_obj);

    csilk_json_t* ch_obj = csilk_json_object();
    if (ch) {
        csilk_json_add_string(ch_obj, "channel_type", csilk_json_get_string(ch, "channel_type"));
        csilk_json_add_string(ch_obj, "channel_name", csilk_json_get_string(ch, "channel_name"));
        csilk_json_add_number(ch_obj, "is_active", (double)db_get_int(ch, "is_active"));
        csilk_json_free(ch);
    } else {
        csilk_json_add_string(ch_obj, "channel_type", "none");
        csilk_json_add_string(ch_obj, "channel_name", "");
        csilk_json_add_number(ch_obj, "is_active", 0);
    }
    csilk_json_t* ilink_st = im_push_usecase_build_ilink_status(pool, user_id);
    if (ilink_st) {
        csilk_json_add_object(ch_obj, "ilink_status", ilink_st);
    }
    csilk_json_add_object(resp, "push_channel", ch_obj);

    *out_resp = resp;
    return 0;
}
