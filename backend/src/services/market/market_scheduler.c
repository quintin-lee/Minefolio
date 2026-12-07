#include "services/market/market_scheduler.h"
#include "application/market/usecases.h"
#include "application/notification/usecases.h"
#include "services/market/exchange_rate_service.h"
#include "services/market/quote_engine.h"
#include "services/ai/tools/mcp/mcp_stdio_pool.h"
#include "services/ai/ai_news_service.h"
#include "infrastructure/repositories/dca_repo_impl.h"
#include "infrastructure/repositories/scheduler_repo_impl.h"
#include "csilk/csilk.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static pthread_t        g_sched_thread;
static pthread_mutex_t  g_sched_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t   g_sched_cond = PTHREAD_COND_INITIALIZER;
static bool             g_sched_running = false;
static csilk_db_pool_t* g_pool = NULL;

static bool g_config_auto_sync = true;
static int  g_config_interval_min = 30;
static char g_config_sync_mode[32] = "trading_hours";

void
market_scheduler_set_config(bool auto_sync, int interval_min, const char* sync_mode)
{
    pthread_mutex_lock(&g_sched_mutex);
    g_config_auto_sync = auto_sync;
    if (interval_min >= 5 && interval_min <= 1440) {
        g_config_interval_min = interval_min;
    }
    if (sync_mode && sync_mode[0]) {
        strncpy(g_config_sync_mode, sync_mode, sizeof(g_config_sync_mode) - 1);
        g_config_sync_mode[sizeof(g_config_sync_mode) - 1] = '\0';
    }
    pthread_mutex_unlock(&g_sched_mutex);
}

void
market_scheduler_get_config(bool*  out_auto_sync,
                            int*   out_interval_min,
                            char*  out_sync_mode,
                            size_t mode_cap)
{
    pthread_mutex_lock(&g_sched_mutex);
    if (out_auto_sync) {
        *out_auto_sync = g_config_auto_sync;
    }
    if (out_interval_min) {
        *out_interval_min = g_config_interval_min;
    }
    if (out_sync_mode && mode_cap > 0) {
        strncpy(out_sync_mode, g_config_sync_mode, mode_cap - 1);
        out_sync_mode[mode_cap - 1] = '\0';
    }
    pthread_mutex_unlock(&g_sched_mutex);
}

static void
check_and_trigger_dca_plans(csilk_db_pool_t* pool, struct tm* tm_now)
{
    if (!pool) {
        return;
    }
    csilk_json_t* plans = mf_dca_repo_plan_list_all_active(pool);
    if (!plans) {
        return;
    }

    int wday = tm_now->tm_wday == 0 ? 7 : tm_now->tm_wday; /* 1-7 */
    int mday = tm_now->tm_mday;                            /* 1-31 */

    char today_str[32];
    snprintf(today_str,
             sizeof(today_str),
             "%04d-%02d-%02d",
             tm_now->tm_year + 1900,
             tm_now->tm_mon + 1,
             tm_now->tm_mday);

    size_t count = csilk_json_array_size(plans);
    for (size_t i = 0; i < count; ++i) {
        csilk_json_t* plan = csilk_json_array_get(plans, i);
        int64_t       plan_id = (int64_t)db_get_int(plan, "id");
        int64_t       user_id = (int64_t)db_get_int(plan, "user_id");
        int64_t       ledger_id = (int64_t)db_get_int(plan, "ledger_id");
        const char*   plan_name = csilk_json_get_string(plan, "name");
        const char*   freq = csilk_json_get_string(plan, "frequency");
        int           dop = (int)db_get_int(plan, "day_of_period");
        double        amount = db_get_num(plan, "amount");

        if (!freq) {
            freq = "monthly";
        }
        bool is_due_today = false;

        if (strcmp(freq, "weekly") == 0) {
            if (dop == wday) {
                is_due_today = true;
            }
        } else if (strcmp(freq, "monthly") == 0) {
            if (dop == mday) {
                is_due_today = true;
            }
        }

        if (is_due_today) {
            int64_t new_exec_id =
                mf_dca_repo_execution_create(pool, plan_id, user_id, today_str, amount);
            if (new_exec_id > 0) {
                CSILK_LOG_I(
                    "DCA scheduler generated pending execution %lld for plan %lld (date: %s)",
                    (long long)new_exec_id,
                    (long long)plan_id,
                    today_str);

                char content[384];
                snprintf(content,
                         sizeof(content),
                         "定投计划「%s」今日到期，计划投入 ¥%.2f，请前往定投计划确认执行。",
                         (plan_name && plan_name[0]) ? plan_name : "未命名定投计划",
                         amount);
                char dedup_key[96];
                snprintf(dedup_key, sizeof(dedup_key), "dca:%lld:%s", (long long)plan_id, today_str);
                notification_emit_cmd_t ncmd = {
                    .user_id = user_id,
                    .ledger_id = ledger_id,
                    .category = "dca",
                    .severity = "info",
                    .title = "定投计划今日到期",
                    .content = content,
                    .action_url = "/plans",
                    .dedup_key = dedup_key,
                };
                notification_usecase_emit(pool, &ncmd, NULL);
            }
        }
    }
    csilk_json_free(plans);
}

void
market_scheduler_check_and_trigger_dca(csilk_db_pool_t* pool, struct tm* tm_now)
{
    check_and_trigger_dca_plans(pool, tm_now);
}

static bool
is_cn_trading_hour(struct tm* tm_now)
{
    /* Monday (1) to Friday (5) */
    if (tm_now->tm_wday < 1 || tm_now->tm_wday > 5) {
        return false;
    }

    int minute_of_day = tm_now->tm_hour * 60 + tm_now->tm_min;

    /* Morning session: 09:30 - 11:30 (570 - 690) */
    if (minute_of_day >= 570 && minute_of_day <= 690) {
        return true;
    }

    /* Afternoon session: 13:00 - 15:05 (780 - 905) */
    if (minute_of_day >= 780 && minute_of_day <= 905) {
        return true;
    }

    return false;
}

static bool
is_us_trading_hour(struct tm* tm_now)
{
    /* US session in Beijing Time (21:30 - 04:00) */
    if (tm_now->tm_wday >= 1 && tm_now->tm_wday <= 5) {
        if (tm_now->tm_hour >= 21 && (tm_now->tm_hour > 21 || tm_now->tm_min >= 30)) {
            return true;
        }
    }
    if (tm_now->tm_wday >= 2 && tm_now->tm_wday <= 6) {
        if (tm_now->tm_hour < 4) {
            return true;
        }
    }
    return false;
}

static bool
is_nightly_settlement(struct tm* tm_now)
{
    /* Monday to Friday 20:30-20:35, 21:30-21:35, 22:30-22:35 for staggered mutual fund NAVs */
    if (tm_now->tm_wday >= 1 && tm_now->tm_wday <= 5) {
        if ((tm_now->tm_hour == 20 || tm_now->tm_hour == 21 || tm_now->tm_hour == 22) &&
            tm_now->tm_min >= 30 && tm_now->tm_min < 35) {
            return true;
        }
    }
    return false;
}

static bool
is_any_equity_market_open(time_t now)
{
    market_clock_item_t clocks[8];
    int                 clock_count = 0;
    quote_engine_calc_market_clocks(now, clocks, 8, &clock_count);
    for (int i = 0; i < clock_count; i++) {
        if (strcmp(clocks[i].status, "open") == 0 || strcmp(clocks[i].status, "pre") == 0) {
            return true;
        }
    }
    return false;
}

/* Caller must hold g_sched_mutex. Snapshots g_pool, drops g_sched_mutex across
 * the DB query, re-acquires g_sched_mutex, and reports whether the scheduler was
 * requested to stop while unlocked. */
static bool
scheduler_is_builtin_enabled_unlocked(const char* handler_name, bool* out_stopped)
{
    csilk_db_pool_t* pool = g_pool;
    pthread_mutex_unlock(&g_sched_mutex);
    bool enabled = mf_scheduler_repo_is_builtin_enabled(pool, handler_name);
    pthread_mutex_lock(&g_sched_mutex);
    if (!g_sched_running) {
        if (out_stopped) {
            *out_stopped = true;
        }
        return false;
    }
    if (out_stopped) {
        *out_stopped = false;
    }
    return enabled;
}

static void
time_to_beijing_tm(time_t now, struct tm* out_tm)
{
    time_t bj = now + (8 * 3600);
    gmtime_r(&bj, out_tm);
}

static void*
scheduler_loop(void* arg)
{
    (void)arg;
    CSILK_LOG_I("Market quote background scheduler started");

    time_t last_sync_time = 0;
    time_t last_nightly_time = 0;
    int    last_dca_check_day = -1;
    int    last_news_check_day = -1;
    int    last_notif_purge_day = -1;
    time_t last_indices_sync = 0;
    time_t last_fx_sync = 0;

    pthread_mutex_lock(&g_sched_mutex);
    while (g_sched_running) {
        time_t    now = time(NULL);
        struct tm tm_now;
        time_to_beijing_tm(now, &tm_now);

        bool should_sync = false;

        /* Check DCA plans once per day */
        if (g_pool && tm_now.tm_yday != last_dca_check_day) {
            last_dca_check_day = tm_now.tm_yday;
            bool stopped = false;
            if (scheduler_is_builtin_enabled_unlocked("dca_plan_trigger", &stopped)) {
                csilk_db_pool_t* pool = g_pool;
                pthread_mutex_unlock(&g_sched_mutex);
                check_and_trigger_dca_plans(pool, &tm_now);
                pthread_mutex_lock(&g_sched_mutex);
                if (!g_sched_running) {
                    break;
                }
            } else if (stopped) {
                break;
            }
        }

        /* 每日自动清理过期站内消息（已读超 30 天 / 未读超 90 天） */
        if (g_pool && tm_now.tm_yday != last_notif_purge_day) {
            last_notif_purge_day = tm_now.tm_yday;
            csilk_db_pool_t* pool = g_pool;
            pthread_mutex_unlock(&g_sched_mutex);
            notification_usecase_purge_expired(pool, 30, 90);
            pthread_mutex_lock(&g_sched_mutex);
            if (!g_sched_running) {
                break;
            }
        }

        /* AI 每日金融资讯分析（每个 tm_yday 触发一次，约在 08:00 后执行） */
        if (g_pool && tm_now.tm_yday != last_news_check_day && tm_now.tm_hour >= 8) {
            last_news_check_day = tm_now.tm_yday;
            bool stopped = false;
            if (scheduler_is_builtin_enabled_unlocked("ai_news_digest", &stopped)) {
                csilk_db_pool_t* pool = g_pool;
                pthread_mutex_unlock(&g_sched_mutex);
                CSILK_LOG_I("Scheduler: triggering daily AI news analysis");
                ai_news_scheduler_tick(pool);
                pthread_mutex_lock(&g_sched_mutex);
                if (!g_sched_running) {
                    break;
                }
            } else if (stopped) {
                break;
            }
        }

        /* 1. Global Market Indices sync (direct to DB: 60s when any equity market open, 15m when closed) */
        if (g_pool && g_config_auto_sync && strcmp(g_config_sync_mode, "manual") != 0) {
            bool any_open = is_any_equity_market_open(now);
            int  indices_interval = any_open ? 60 : 900;
            if (now - last_indices_sync >= indices_interval) {
                last_indices_sync = now;
                bool stopped = false;
                if (scheduler_is_builtin_enabled_unlocked("global_indices_sync", &stopped)) {
                    csilk_db_pool_t* pool = g_pool;
                    pthread_mutex_unlock(&g_sched_mutex);
                    quote_engine_sync_indices_to_db(pool);
                    pthread_mutex_lock(&g_sched_mutex);
                    if (!g_sched_running) {
                        break;
                    }
                } else if (stopped) {
                    break;
                }
            }
        }

        /* 2.5 MCP stdio 池巡检：回收空闲超过 TTL 的子进程（内部带 TTL<=0 短路），
         * 每 30s 心跳一次即可，代价可忽略 */
        {
            bool stopped = false;
            if (scheduler_is_builtin_enabled_unlocked("mcp_pool_cleanup", &stopped)) {
                pthread_mutex_unlock(&g_sched_mutex);
                mf_mcp_stdio_pool_evict_idle();
                pthread_mutex_lock(&g_sched_mutex);
                if (!g_sched_running) {
                    break;
                }
            } else if (stopped) {
                break;
            }
        }

        /* 2. Forex Exchange Rates sync (Mon-Fri every 30m, skip weekends) */
        if (g_config_auto_sync && strcmp(g_config_sync_mode, "manual") != 0) {
            bool is_weekday = (tm_now.tm_wday >= 1 && tm_now.tm_wday <= 5);
            int  fx_interval = 1800; /* 30 minutes */
            if ((last_fx_sync == 0 || is_weekday) && (now - last_fx_sync >= fx_interval)) {
                last_fx_sync = now;
                bool stopped = false;
                if (scheduler_is_builtin_enabled_unlocked("forex_rates_sync", &stopped)) {
                    pthread_mutex_unlock(&g_sched_mutex);
                    exchange_rate_refresh_all();
                    pthread_mutex_lock(&g_sched_mutex);
                    if (!g_sched_running) {
                        break;
                    }
                } else if (stopped) {
                    break;
                }
            }
        }

        if (g_config_auto_sync && strcmp(g_config_sync_mode, "manual") != 0) {
            bool stopped = false;
            if (scheduler_is_builtin_enabled_unlocked("market_quote_sync", &stopped)) {
                if (g_config_auto_sync && strcmp(g_config_sync_mode, "manual") != 0) {
                    if (strcmp(g_config_sync_mode, "interval") == 0) {
                        int interval_sec =
                            g_config_interval_min > 0 ? (g_config_interval_min * 60) : 1800;
                        if (now - last_sync_time >= interval_sec) {
                            should_sync = true;
                            last_sync_time = now;
                        }
                    } else {
                        /* Default "trading_hours" smart mode */
                        int interval_sec =
                            g_config_interval_min > 0 ? (g_config_interval_min * 60) : 900;
                        if (interval_sec < 300) {
                            interval_sec = 300;
                        }

                        /* Active during CN or US market sessions */
                        if ((is_cn_trading_hour(&tm_now) || is_us_trading_hour(&tm_now)) &&
                            (now - last_sync_time >= interval_sec)) {
                            should_sync = true;
                            last_sync_time = now;
                        }

                        /* Nightly mutual fund settlement */
                        if (is_nightly_settlement(&tm_now) && (now - last_nightly_time >= 3000)) {
                            should_sync = true;
                            last_nightly_time = now;
                            CSILK_LOG_I("Market scheduler triggering nightly fund settlement sync");
                        }
                    }
                }
            } else if (stopped) {
                break;
            }
        }

        if (should_sync && g_pool) {
            csilk_db_pool_t* pool = g_pool;
            pthread_mutex_unlock(&g_sched_mutex);
            int synced = 0, failed = 0;
            market_usecase_do_sync_user(pool, 0, &synced, &failed);
            CSILK_LOG_I("Market scheduler completed sync: %d synced, %d failed", synced, failed);
            pthread_mutex_lock(&g_sched_mutex);
            if (!g_sched_running) {
                break;
            }
        }

        /* Wait 30 seconds or until notified (MONOTONIC absolute deadline,
         * immune to NTP wall-clock rollback that would make REALTIME spin). */
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        ts.tv_sec += 30;
        pthread_cond_timedwait(&g_sched_cond, &g_sched_mutex, &ts);
    }
    pthread_mutex_unlock(&g_sched_mutex);

    CSILK_LOG_I("Market quote background scheduler stopped");
    return NULL;
}

int
market_scheduler_start(csilk_db_pool_t* pool)
{
    pthread_mutex_lock(&g_sched_mutex);
    if (g_sched_running) {
        pthread_mutex_unlock(&g_sched_mutex);
        return 0;
    }
    pthread_mutex_unlock(&g_sched_mutex);

    /* Pre-warm exchange rates from database history into memory table */
    exchange_rate_preload_from_db(pool);

    pthread_mutex_lock(&g_sched_mutex);
    if (g_sched_running) {
        pthread_mutex_unlock(&g_sched_mutex);
        return 0;
    }

    quote_engine_reset_stop();
    ai_news_reset_stop();
    g_pool = pool;
    g_sched_running = true;

    /* Re-bind the condvar to CLOCK_MONOTONIC before the worker thread starts,
     * so timedwait deadlines are immune to NTP wall-clock rollback. Done on the
     * caller thread (no concurrent signal/stop in flight) to avoid a destroy
     * racing a stop signal. */
    pthread_condattr_t cattr;
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_destroy(&g_sched_cond);
    pthread_cond_init(&g_sched_cond, &cattr);
    pthread_condattr_destroy(&cattr);

    if (pthread_create(&g_sched_thread, NULL, scheduler_loop, NULL) != 0) {
        CSILK_LOG_E("Failed to create market scheduler thread");
        g_sched_running = false;
        pthread_mutex_unlock(&g_sched_mutex);
        return -1;
    }
    pthread_mutex_unlock(&g_sched_mutex);

    return 0;
}

void
market_scheduler_stop(void)
{
    pthread_mutex_lock(&g_sched_mutex);
    if (!g_sched_running) {
        pthread_mutex_unlock(&g_sched_mutex);
        return;
    }

    g_sched_running = false;
    quote_engine_request_stop();
    ai_news_request_stop();
    pthread_cond_broadcast(&g_sched_cond);
    pthread_mutex_unlock(&g_sched_mutex);

    pthread_join(g_sched_thread, NULL);
}
