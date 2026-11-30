#include "core/scheduler/scheduler_engine_internal.h"

static void*                    s_db_pool = NULL;
static scheduler_worker_pool_t* s_worker_pool = NULL;
static pthread_t                s_engine_thread;
static bool                     s_engine_thread_started = false;
static pthread_mutex_t          s_engine_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t           s_engine_cond = PTHREAD_COND_INITIALIZER;
static bool                     s_running = false;
static bool                     s_reload_requested = false;
static int                      s_last_sleep_sec = 60;
static atomic_int               s_ai_jobs_running = 0;
static scheduler_push_hooks_t   s_push_hooks = {0};

const scheduler_push_hooks_t*
mf_sched_get_push_hooks(void)
{
    return &s_push_hooks;
}

atomic_int*
mf_sched_ai_jobs_running_ptr(void)
{
    return &s_ai_jobs_running;
}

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

int
scheduler_engine_get_last_sleep_sec(void)
{
    pthread_mutex_lock(&s_engine_lock);
    int sec = s_last_sleep_sec;
    pthread_mutex_unlock(&s_engine_lock);
    return sec;
}

int
scheduler_engine_get_ai_jobs_running(void)
{
    return atomic_load(&s_ai_jobs_running);
}

void
mf_sched_get_now_str(char* buf, size_t len)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(buf, len, "%Y-%m-%d %H:%M:%S", &tm_now);
}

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
        free(ctx);
        return -1;
    }
    return 0;
}

static void
on_market_event_received(int event_type, const char* key, double val, void* user_data)
{
    (void)user_data;

    pthread_mutex_lock(&s_engine_lock);
    void*                    db_pool = s_running ? s_db_pool : NULL;
    scheduler_worker_pool_t* wp = s_running ? s_worker_pool : NULL;
    pthread_mutex_unlock(&s_engine_lock);

    if (!db_pool || !wp) {
        return;
    }

    /* Query active market event jobs */
    csilk_json_t* rows = scheduler_repo_list_enabled_by_trigger(db_pool, "market_event");
    if (!rows) {
        return;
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
            scheduler_engine_trigger_job_now(job_id, user_id, trigger_reason);
        }
    }

    csilk_json_free(rows);
}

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

        /* 1. Poll database for scheduled cron jobs */
        time_t now_sec = time(NULL);
        time_t min_future_sec = 0;
        size_t count = 0;

        if (s_db_pool) {
            char now_str[64];
            mf_sched_get_now_str(now_str, sizeof(now_str));

            csilk_json_t* rows = scheduler_repo_list_enabled_by_trigger(s_db_pool, "cron");
            if (rows) {
                count = csilk_json_array_size(rows);
                for (size_t i = 0; i < count; i++) {
                    csilk_json_t* row = csilk_json_array_get(rows, i);
                    int64_t       job_id = db_get_int(row, "id");
                    int64_t       user_id = db_get_int(row, "user_id");
                    const char*   tcfg_s = csilk_json_get_string(row, "trigger_config");
                    const char*   next_run = csilk_json_get_string(row, "next_run_at");

                    /* If next_run_at is empty or already in the past, handle it */
                    if (!next_run || !*next_run) {
                        /* Compute next_run_at */
                        if (tcfg_s && *tcfg_s) {
                            csilk_json_t* tjson = csilk_json_parse(tcfg_s);
                            if (tjson) {
                                const char* cron_s = csilk_json_get_string(tjson, "cron");
                                if (cron_s && *cron_s) {
                                    char next_buf[64];
                                    if (cron_format_next_str(
                                            cron_s, now_sec, next_buf, sizeof(next_buf)) == 0) {
                                        mf_scheduler_repo_job_update_last_run(
                                            s_db_pool, job_id, "", 0, next_buf);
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
                        /* Calculate next run time */
                        char next_buf[64] = "";
                        if (tcfg_s && *tcfg_s) {
                            csilk_json_t* tjson = csilk_json_parse(tcfg_s);
                            if (tjson) {
                                const char* cron_s = csilk_json_get_string(tjson, "cron");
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
                            /* Atomic CAS: only the node that wins the transition dispatches the run */
                            int claimed = mf_scheduler_repo_job_claim_cron_run(
                                s_db_pool, job_id, next_run, next_buf);
                            if (claimed) {
                                scheduler_engine_trigger_job_now(job_id, user_id, "cron_tick");
                            }
                        }
                    } else {
                        /* Future job */
                        time_t nr_sec = parse_time_str(next_run);
                        if (nr_sec > now_sec && (min_future_sec == 0 || nr_sec < min_future_sec)) {
                            min_future_sec = nr_sec;
                        }
                    }
                }
                csilk_json_free(rows);
            }
            if (s_push_hooks.expire_stale) {
                s_push_hooks.expire_stale(s_db_pool);
            }
        }

        /* 2. Compute dynamic sleep interval (capped at 60s for clock skew / safety) */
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

int
scheduler_engine_start(void* pool)
{
    pthread_mutex_lock(&s_engine_lock);
    if (s_running) {
        pthread_mutex_unlock(&s_engine_lock);
        return 0;
    }

    atomic_store(&s_ai_jobs_running, 0);
    s_db_pool = pool;

    /* Seed built-in scheduled tasks idempotently */
    if (s_push_hooks.seed_builtin_jobs) {
        s_push_hooks.seed_builtin_jobs(pool);
    }

    s_worker_pool = scheduler_worker_pool_create(3);
    if (!s_worker_pool) {
        pthread_mutex_unlock(&s_engine_lock);
        return -1;
    }

    pthread_condattr_t cattr;
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_destroy(&s_engine_cond);
    pthread_cond_init(&s_engine_cond, &cattr);
    pthread_condattr_destroy(&cattr);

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
    return 0;
}

void
scheduler_engine_stop(void)
{
    pthread_mutex_lock(&s_engine_lock);
    if (!s_running) {
        pthread_mutex_unlock(&s_engine_lock);
        return;
    }
    s_running = false;
    bool join_engine = s_engine_thread_started;
    s_engine_thread_started = false;
    pthread_cond_broadcast(&s_engine_cond);
    pthread_mutex_unlock(&s_engine_lock);

    /* Unsubscribe market event listeners BEFORE tearing down worker pool or DB pool */
    scheduler_event_reset();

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
    pthread_mutex_unlock(&s_engine_lock);

    atomic_store(&s_ai_jobs_running, 0);
}

bool
scheduler_engine_is_running(void)
{
    pthread_mutex_lock(&s_engine_lock);
    bool r = s_running;
    pthread_mutex_unlock(&s_engine_lock);
    return r;
}

void
scheduler_engine_notify_reload(void)
{
    pthread_mutex_lock(&s_engine_lock);
    s_reload_requested = true;
    pthread_cond_broadcast(&s_engine_cond);
    pthread_mutex_unlock(&s_engine_lock);
}

void
scheduler_engine_register_push_hooks(const scheduler_push_hooks_t* hooks)
{
    if (!hooks) {
        return;
    }
    s_push_hooks = *hooks;
}
