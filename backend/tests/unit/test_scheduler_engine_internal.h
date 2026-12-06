#pragma once

static const char*
get_migrations_path(void)
{
    if (access("sql/migrations", F_OK) == 0) {
        return "sql/migrations";
    }
    if (access("backend/sql/migrations", F_OK) == 0) {
        return "backend/sql/migrations";
    }
    return "../sql/migrations";
}

typedef struct {
    atomic_bool* stop_flag;
    int64_t      start_seq;
} event_race_arg_t;

static void*
event_race_publisher_thread(void* arg)
{
    event_race_arg_t* ctx = (event_race_arg_t*)arg;
    int64_t           seq = ctx->start_seq;
    while (!atomic_load(ctx->stop_flag)) {
        char mkt[32];
        snprintf(mkt, sizeof(mkt), "MKT_%lld", (long long)seq);
        scheduler_event_publish_price_spike(seq, "NVDA", (seq % 10 == 0) ? 8.2 : 1.0);
        scheduler_event_publish_market_closed(mkt);
        seq++;
    }
    return NULL;
}

static void
wait_job_last_run_success(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          bool             is_admin,
                          int64_t          job_id,
                          int              timeout_ms)
{
    for (int waited_ms = 0; waited_ms < timeout_ms; waited_ms += 20) {
        csilk_json_t* job = mf_scheduler_repo_job_get(pool, user_id, is_admin, job_id);
        if (job) {
            const char* st = csilk_json_get_string(job, "last_run_status");
            if (st && strcmp(st, "success") == 0 && scheduler_engine_get_ai_jobs_running() == 0) {
                csilk_json_free(job);
                return;
            }
            csilk_json_free(job);
        }
        usleep(20000);
    }
}

static void
wait_job_log_success(csilk_db_pool_t* pool,
                     int64_t          user_id,
                     bool             is_admin,
                     int64_t          job_id,
                     int              timeout_ms)
{
    for (int waited_ms = 0; waited_ms < timeout_ms; waited_ms += 20) {
        int64_t       total_logs = 0;
        csilk_json_t* logs =
            mf_scheduler_repo_log_list(pool, user_id, is_admin, job_id, 1, 10, &total_logs);
        if (logs) {
            if (csilk_json_array_size(logs) > 0) {
                const char* st = csilk_json_get_string(csilk_json_array_get(logs, 0), "status");
                if (st && strcmp(st, "success") == 0 &&
                    scheduler_engine_get_ai_jobs_running() == 0) {
                    csilk_json_free(logs);
                    return;
                }
            }
            csilk_json_free(logs);
        }
        usleep(20000);
    }
}
