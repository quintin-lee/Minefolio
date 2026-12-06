#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "application/ai/im_bot_instance_usecases.h"
#include "application/ai/im_push_usecases.h"
#include "application/scheduler/dtos.h"
#include "application/scheduler/usecases.h"
#include "common/db.h"
#include "common/jwt.h"
#include "config/secret.h"
#include "csilk/app/app.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "infrastructure/repositories/im_push_outbox_repo_impl.h"
#include "infrastructure/repositories/scheduler_repo_impl.h"
#include "interfaces/http/controllers/scheduler_controller.h"
#include "middlewares/jwt_middleware.h"

static const char* TEST_DB_PATH = "/tmp/test_mf_im_push_outbox.db";

#include "test_im_push_outbox_internal1.h"

static void*
mock_ilink_test_ack_worker(void* arg)
{
    test_worker_ctx_t* w = (test_worker_ctx_t*)arg;
    const char*        res = w->ack_result ? w->ack_result : "sent";
    const char*        aerr = w->ack_err ? w->ack_err : "";
    for (int i = 0; i < 40; ++i) {
        csilk_json_t* items = NULL;
        int           code = 0;
        char          err[128] = {0};
        if (im_push_usecase_gateway_claim(w->pool,
                                          w->inst_id,
                                          true,
                                          "2026-11-25T13:00:00Z",
                                          5,
                                          &items,
                                          &code,
                                          err,
                                          sizeof(err)) == 0 &&
            items && csilk_json_array_size(items) > 0) {
            csilk_json_t* row = csilk_json_array_get(items, 0);
            int64_t       pid = db_get_int(row, "id");
            assert(im_push_usecase_gateway_ack(
                       w->pool, w->inst_id, pid, res, aerr, 0, &code, err, sizeof(err)) == 0);
            csilk_json_free(items);
            return NULL;
        }
        if (items) {
            csilk_json_free(items);
        }
        struct timespec req = {0, 25000000L}; /* 25ms */
        nanosleep(&req, NULL);
    }
    return NULL;
}

#include "test_im_push_outbox_internal2.h"

static long
mono_elapsed_ms(struct timespec t0, struct timespec t1)
{
    return (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
}

#include "test_im_push_outbox_internal3.h"

#include "test_im_push_outbox_internal4.h"

static void
test_waiting_context_refresh_unlocks_immediately(csilk_db_pool_t* pool)
{
    int64_t u_id = seed_user_and_active_instance(pool, "ctx_wake_u", "bot_wake", "wx_wake");
    csilk_json_t* inst = mf_im_bot_instance_get_by_user(pool, u_id, "wechat", "ilink");
    assert(inst != NULL);
    int64_t inst_id = db_get_int(inst, "id");
    csilk_json_free(inst);

    int64_t p_wc = 0, p_retried_wc = 0;
    char    err[128] = {0};
    assert(im_push_usecase_enqueue(
               pool, u_id, 0, "scheduler", "WaitingCtx", "Body1", 1800, &p_wc, err, sizeof(err)) ==
           0);
    assert(im_push_usecase_enqueue(pool,
                                   u_id,
                                   0,
                                   "scheduler",
                                   "RetriedWaitingCtx",
                                   "Body2",
                                   1800,
                                   &p_retried_wc,
                                   err,
                                   sizeof(err)) == 0);

    csilk_json_t* items = NULL;
    int           code = 0;
    assert(im_push_usecase_gateway_claim(
               pool, inst_id, true, "2026-11-29T10:00:00Z", 5, &items, &code, err, sizeof(err)) ==
           0);
    assert(items && csilk_json_array_size(items) == 2);
    csilk_json_free(items);
    items = NULL;

    /* p_wc gets waiting_context (+30s delay, attempts stays 0);
     * p_retried_wc goes through retry (attempts=1), then waiting_context (attempts stays 1, +30s) */
    assert(im_push_usecase_gateway_ack(
               pool, inst_id, p_wc, "waiting_context", "需刷新", 0, &code, err, sizeof(err)) == 0);
    assert(im_push_usecase_gateway_ack(
               pool, inst_id, p_retried_wc, "retry", "network", 0, &code, err, sizeof(err)) == 0);

    char retried_id_s[32];
    snprintf(retried_id_s, sizeof(retried_id_s), "%lld", (long long)p_retried_wc);
    assert(csilk_db_exec_param(pool,
                               "UPDATE im_push_outbox SET next_attempt_at_ts = 0 WHERE id = ?",
                               (const char*[]){retried_id_s, NULL}) == 0);
    assert(im_push_usecase_gateway_claim(
               pool, inst_id, true, "2026-11-29T10:00:00Z", 5, &items, &code, err, sizeof(err)) ==
           0);
    assert(items && csilk_json_array_size(items) == 1);
    assert(db_get_int(csilk_json_array_get(items, 0), "id") == p_retried_wc);
    csilk_json_free(items);
    items = NULL;
    assert(im_push_usecase_gateway_ack(pool,
                                       inst_id,
                                       p_retried_wc,
                                       "waiting_context",
                                       "需刷新",
                                       0,
                                       &code,
                                       err,
                                       sizeof(err)) == 0);

    /* Same timestamp: neither should be unlocked early */
    assert(im_push_usecase_gateway_claim(
               pool, inst_id, true, "2026-11-29T10:00:00Z", 5, &items, &code, err, sizeof(err)) ==
           0);
    assert(items && csilk_json_array_size(items) == 0);
    csilk_json_free(items);
    items = NULL;

    /* Newer context_updated_at wakes both attempts=0 and attempts>0 pending rows immediately */
    assert(im_push_usecase_gateway_claim(
               pool, inst_id, true, "2026-11-29T10:01:00Z", 5, &items, &code, err, sizeof(err)) ==
           0);
    assert(items && csilk_json_array_size(items) == 2);
    assert(db_get_int(csilk_json_array_get(items, 0), "id") == p_wc);
    assert(db_get_int(csilk_json_array_get(items, 1), "id") == p_retried_wc);
    csilk_json_free(items);

    assert(im_push_usecase_gateway_ack(
               pool, inst_id, p_wc, "sent", "", 0, &code, err, sizeof(err)) == 0);
    assert(im_push_usecase_gateway_ack(
               pool, inst_id, p_retried_wc, "sent", "", 0, &code, err, sizeof(err)) == 0);
    printf("  [OK] test_waiting_context_refresh_unlocks_immediately\n");
}

int
main(void)
{
    printf("=== Starting im_push_outbox Unit Tests ===\n");
    csilk_db_pool_t* pool = setup_db();
    test_outbox_repo_lifecycle(pool);
    test_ack_state_machine_and_expiry(pool);
    test_mark_expired_by_id(pool);
    test_inbound_validation_and_activate_switch(pool);
    test_list_active_channels(pool);
    test_rollup_variants(pool);
    test_push_usecases(pool);
    test_scheduler_ilink_channel(pool);
    test_scheduler_ilink_channel_cancellable(pool);
    test_scheduler_controller_channel_test_paths(pool);
    test_waiting_context_refresh_unlocks_immediately(pool);
    csilk_db_pool_free(pool);
    cleanup_db_files();
    printf("=== im_push_outbox Unit Tests Passed! ===\n");
    return 0;
}
