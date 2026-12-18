#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/scheduler/scheduler_engine.h"
#include "core/scheduler/scheduler_events.h"
#include "core/scheduler/scheduler_worker_pool.h"
#include "csilk/drivers/db.h"

typedef struct {
    pthread_mutex_t* mu;
    pthread_cond_t*  cv;
    bool*            started;
    bool*            release;
    atomic_int*      executed;
} blocking_task_arg_t;

typedef struct {
    atomic_int* counter;
} count_task_arg_t;

static void
blocking_worker_task(void* raw)
{
    blocking_task_arg_t* arg = (blocking_task_arg_t*)raw;
    pthread_mutex_lock(arg->mu);
    *arg->started = true;
    pthread_cond_broadcast(arg->cv);
    while (!*arg->release) {
        pthread_cond_wait(arg->cv, arg->mu);
    }
    pthread_mutex_unlock(arg->mu);
    atomic_fetch_add(arg->executed, 1);
    free(arg);
}

static void
counting_worker_task(void* raw)
{
    count_task_arg_t* arg = (count_task_arg_t*)raw;
    atomic_fetch_add(arg->counter, 1);
    free(arg);
}

static int64_t
elapsed_ms(struct timespec a, struct timespec b)
{
    return (b.tv_sec - a.tv_sec) * 1000LL + (b.tv_nsec - a.tv_nsec) / 1000000LL;
}

static void
test_scheduler_null_rows_stop_fast(void)
{
    /* Unmigrated :memory: SQLite has no scheduled_jobs table -> scheduler_repo_list_enabled_by_trigger
     * returns NULL on both market_event callback and cron poll loop. Previously s_inflight_events
     * stayed 1 on NULL rows and caused scheduler_engine_stop() to hang forever. */
    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    scheduler_event_reset();
    assert(scheduler_engine_start(pool) == 0);
    assert(scheduler_engine_is_running() == true);

    scheduler_event_publish_price_spike(42, "NULL_ROWS_SYM", 9.5);
    scheduler_event_publish_market_closed("NULL_ROWS_MKT");

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    scheduler_engine_stop();
    clock_gettime(CLOCK_MONOTONIC, &t1);

    int64_t stop_ms = elapsed_ms(t0, t1);
    printf("PASS: test_scheduler_null_rows_stop_fast (stop elapsed=%lld ms)\n",
           (long long)stop_ms);
    assert(stop_ms < 1000LL);
    assert(scheduler_engine_is_running() == false);

    csilk_db_pool_free(pool);
}

static void
test_worker_pool_bounded_queue_no_leak(void)
{
    /* Default pool queue limit is 1024 */
    scheduler_worker_pool_t* def_wp = scheduler_worker_pool_create(1);
    assert(def_wp != NULL);
    assert(scheduler_worker_pool_max_queue_size(def_wp) == SCHEDULER_WORKER_POOL_DEFAULT_MAX_QUEUE);
    assert(scheduler_worker_pool_queued_count(def_wp) == 0);
    scheduler_worker_pool_destroy(def_wp);

    /* Explicit bounded queue: 1 thread, capacity 2 */
    scheduler_worker_pool_t* wp = scheduler_worker_pool_create_ex(1, 2);
    assert(wp != NULL);
    assert(scheduler_worker_pool_max_queue_size(wp) == 2);

    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t  cv = PTHREAD_COND_INITIALIZER;
    bool            started = false;
    bool            release = false;
    atomic_int      executed = 0;

    blocking_task_arg_t* blk = (blocking_task_arg_t*)calloc(1, sizeof(*blk));
    assert(blk != NULL);
    blk->mu = &mu;
    blk->cv = &cv;
    blk->started = &started;
    blk->release = &release;
    blk->executed = &executed;

    assert(scheduler_worker_pool_submit(wp, blocking_worker_task, blk) == 0);

    pthread_mutex_lock(&mu);
    while (!started) {
        pthread_cond_wait(&cv, &mu);
    }
    pthread_mutex_unlock(&mu);

    /* Worker thread is now busy; next 2 tasks fill the queue */
    count_task_arg_t* c1 = (count_task_arg_t*)calloc(1, sizeof(*c1));
    count_task_arg_t* c2 = (count_task_arg_t*)calloc(1, sizeof(*c2));
    count_task_arg_t* c3 = (count_task_arg_t*)calloc(1, sizeof(*c3));
    assert(c1 && c2 && c3);
    c1->counter = &executed;
    c2->counter = &executed;
    c3->counter = &executed;

    assert(scheduler_worker_pool_submit(wp, counting_worker_task, c1) == 0);
    assert(scheduler_worker_pool_submit(wp, counting_worker_task, c2) == 0);
    assert(scheduler_worker_pool_queued_count(wp) == 2);

    /* 3rd queued task exceeds capacity -> must return negative error code and remain unexecuted */
    int full_rc = scheduler_worker_pool_submit(wp, counting_worker_task, c3);
    assert(full_rc == SCHEDULER_WORKER_POOL_ERR_FULL);
    assert(full_rc < 0);
    free(c3);
    assert(scheduler_worker_pool_queued_count(wp) == 2);

    /* Invalid NULL function / NULL pool guards */
    assert(scheduler_worker_pool_submit(wp, NULL, NULL) < 0);
    assert(scheduler_worker_pool_submit(NULL, counting_worker_task, NULL) < 0);
    assert(scheduler_worker_pool_queued_count(NULL) == 0);
    assert(scheduler_worker_pool_max_queue_size(NULL) == 0);

    /* Unblock worker and drain cleanly */
    pthread_mutex_lock(&mu);
    release = true;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&mu);

    scheduler_worker_pool_destroy(wp);
    assert(atomic_load(&executed) == 3);

    pthread_mutex_destroy(&mu);
    pthread_cond_destroy(&cv);
    printf("PASS: test_worker_pool_bounded_queue_no_leak\n");
}

static void
test_scheduler_null_pool_and_dropped_table_recovery(void)
{
    scheduler_event_reset();
    assert(scheduler_engine_start(NULL) == 0);
    assert(scheduler_engine_is_running() == true);
    scheduler_event_publish_price_spike(1, "NULL_POOL_SYM", 10.0);
    scheduler_engine_stop();
    assert(scheduler_engine_is_running() == false);

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);
    assert(csilk_db_exec(pool,
                         "CREATE TABLE scheduled_jobs ("
                         "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                         "user_id INTEGER NOT NULL,"
                         "trigger_type TEXT NOT NULL,"
                         "trigger_config TEXT,"
                         "enabled INTEGER NOT NULL DEFAULT 1)") == 0);

    scheduler_event_reset();
    assert(scheduler_engine_start(pool) == 0);
    assert(scheduler_engine_is_running() == true);

    /* Simulate runtime DB query failure returning NULL by dropping the table while running */
    assert(csilk_db_exec(pool, "DROP TABLE scheduled_jobs") == 0);
    for (int i = 0; i < 5; i++) {
        scheduler_event_publish_price_spike(100 + i, "DROP_TBL", 12.5);
        scheduler_event_publish_market_closed("DROP_MKT");
    }

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    scheduler_engine_stop();
    clock_gettime(CLOCK_MONOTONIC, &t1);

    int64_t stop_ms = elapsed_ms(t0, t1);
    printf("PASS: test_scheduler_null_pool_and_dropped_table_recovery (stop=%lld ms)\n",
           (long long)stop_ms);
    assert(stop_ms < 1000LL);
    assert(scheduler_engine_is_running() == false);

    csilk_db_pool_free(pool);
}

int
main(void)
{
    printf("=== Running test_scheduler_hardening ===\n");
    csilk_db_init();
    test_scheduler_null_rows_stop_fast();
    test_scheduler_null_pool_and_dropped_table_recovery();
    test_worker_pool_bounded_queue_no_leak();
    printf("=== All test_scheduler_hardening tests passed ===\n");
    return 0;
}
