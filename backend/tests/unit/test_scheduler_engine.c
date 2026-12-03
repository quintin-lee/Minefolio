#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "application/ai/im_push_usecases.h"
#include "application/scheduler/dtos.h"
#include "application/scheduler/usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/scheduler/scheduler_engine.h"
#include "core/scheduler/scheduler_engine_internal.h"
#include "core/scheduler/scheduler_events.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "csilk/csilk.h"
#include "csilk/drivers/db.h"
#include "csilk/drivers/db/migration.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "infrastructure/repositories/im_push_outbox_repo_impl.h"
#include "infrastructure/repositories/scheduler_repo_impl.h"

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

int
main(void)
{
    printf("=== Starting Scheduler Engine Unit Tests ===\n");
    csilk_db_init();

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(pool, get_migrations_path(), &engine) == 0 && engine != NULL);
    int applied = 0;
    assert(csilk_migration_apply(engine, &applied) == 0);
    csilk_migration_engine_free(engine);

    /* 1. Test Engine Startup */
    scheduler_application_register_push_hooks();
    assert(scheduler_engine_start(pool) == 0);
    assert(scheduler_engine_is_running() == true);
    assert(scheduler_engine_get_ai_jobs_running() == 0);

    /* 2. Test Manual Immediate Trigger */
    int64_t job_id = mf_scheduler_repo_job_create(
        pool,
        1,
        "Nightly Analysis",
        "Nightly portfolio evaluation",
        "ai_prompt",
        "cron",
        "{\"cron\":\"0 22 * * *\"}",
        "{\"prompt\":\"Evaluate cashflow status\",\"with_holdings\":true}",
        "silent_db",
        "{}",
        "");
    assert(job_id > 0);

    assert(scheduler_engine_trigger_job_now(job_id, 1, "manual_invoke") == 0);

    /* Wait for worker thread to finish updating both run log and job last_run_status */
    wait_job_last_run_success(pool, 1, false, job_id, 10000);

    /* Verify run log */
    int64_t       total_logs = 0;
    csilk_json_t* logs = mf_scheduler_repo_log_list(pool, 1, false, job_id, 1, 10, &total_logs);
    assert(logs != NULL);
    assert(total_logs >= 1);
    csilk_json_t* l0 = csilk_json_array_get(logs, 0);
    assert(strcmp(csilk_json_get_string(l0, "status"), "success") == 0);
    assert(strcmp(csilk_json_get_string(l0, "trigger_reason"), "manual_invoke") == 0);
    assert(strstr(csilk_json_get_string(l0, "output_summary"), "AI 简报") != NULL);
    csilk_json_free(logs);

    /* Verify job last run status and next run time */
    csilk_json_t* job = mf_scheduler_repo_job_get(pool, 1, false, job_id);
    assert(job != NULL);
    assert(strcmp(csilk_json_get_string(job, "last_run_status"), "success") == 0);
    assert(strlen(csilk_json_get_string(job, "next_run_at")) > 0);
    csilk_json_free(job);
    assert(scheduler_engine_get_ai_jobs_running() == 0);

    /* 3. Test Cooldown Logic */
    assert(scheduler_event_check_and_update_cooldown("TSLA_COOLDOWN_TEST", 10) == true);
    assert(scheduler_event_check_and_update_cooldown("TSLA_COOLDOWN_TEST", 10) == false);
    assert(scheduler_event_check_and_update_cooldown("AAPL_COOLDOWN_TEST", 10) == true);

    /* 4. Test Market Event Triggering */
    int64_t mkt_job_id =
        mf_scheduler_repo_job_create(pool,
                                     1,
                                     "Spike Alert",
                                     "Detect abnormal spike",
                                     "ai_prompt",
                                     "market_event",
                                     "{\"event\":\"price_spike\",\"threshold\":5.0}",
                                     "{\"prompt\":\"Analyze market spike\"}",
                                     "silent_db",
                                     "{}",
                                     "");
    assert(mkt_job_id > 0);

    /* Trigger price spike event for NVDA */
    scheduler_event_publish_price_spike(1001, "NVDA", 8.2);

    /* Wait for event handling and worker thread execution */
    wait_job_log_success(pool, 1, false, mkt_job_id, 10000);

    total_logs = 0;
    csilk_json_t* mkt_logs =
        mf_scheduler_repo_log_list(pool, 1, false, mkt_job_id, 1, 10, &total_logs);
    assert(mkt_logs != NULL);
    assert(total_logs >= 1);
    csilk_json_t* ml0 = csilk_json_array_get(mkt_logs, 0);
    assert(strcmp(csilk_json_get_string(ml0, "status"), "success") == 0);
    assert(strstr(csilk_json_get_string(ml0, "trigger_reason"), "price_spike") != NULL);
    csilk_json_free(mkt_logs);

    /* 4a-2. Test string threshold parsing and <=0 threshold fallback to default 5.0 */
    int64_t str_thresh_job_id = mf_scheduler_repo_job_create(pool,
                                                             1,
                                                             "String Threshold Alert",
                                                             "Detect spike with string threshold",
                                                             "ai_prompt",
                                                             "market_event",
                                                             "{\"event\":\"price_spike\",\"threshold\":\"3.5\"}",
                                                             "{\"prompt\":\"Analyze MSFT spike\"}",
                                                             "silent_db",
                                                             "{}",
                                                             "");
    int64_t zero_thresh_job_id = mf_scheduler_repo_job_create(pool,
                                                              1,
                                                              "Zero Threshold Alert",
                                                              "Fallback to 5.0 when threshold <= 0",
                                                              "ai_prompt",
                                                              "market_event",
                                                              "{\"event\":\"price_spike\",\"threshold\":0}",
                                                              "{\"prompt\":\"Analyze GOOG spike\"}",
                                                              "silent_db",
                                                              "{}",
                                                              "");
    assert(str_thresh_job_id > 0 && zero_thresh_job_id > 0);
    scheduler_event_publish_price_spike(1002, "MSFT", 4.0);
    wait_job_log_success(pool, 1, false, str_thresh_job_id, 10000);
    total_logs = 0;
    csilk_json_t* st_logs =
        mf_scheduler_repo_log_list(pool, 1, false, str_thresh_job_id, 1, 10, &total_logs);
    assert(st_logs && total_logs >= 1);
    csilk_json_free(st_logs);

    /* 4.0 < default 5.0, so threshold:0 job must NOT have fired */
    total_logs = 0;
    csilk_json_t* zt_logs =
        mf_scheduler_repo_log_list(pool, 1, false, zero_thresh_job_id, 1, 10, &total_logs);
    assert(zt_logs && total_logs == 0);
    csilk_json_free(zt_logs);

    /* 4b. Test Built-in Broadcast with wechat_ilink Outbox Rollup */
    const char* u_names[2] = {"bc_u1", "bc_u2"};
    int64_t     u_ids[2] = {0, 0};
    int64_t     inst_ids[2] = {0, 0};
    for (int idx = 0; idx < 2; ++idx) {
        assert(csilk_db_exec_param(pool,
                                   "INSERT INTO users (username, password) VALUES (?, 'hash')",
                                   (const char*[]){u_names[idx], NULL}) == 0);
        csilk_json_t* ures =
            csilk_db_query_param_json(pool,
                                      "SELECT id FROM users WHERE username=? LIMIT 1",
                                      (const char*[]){u_names[idx], NULL});
        assert(ures && csilk_json_array_size(ures) == 1);
        u_ids[idx] = db_get_int(csilk_json_array_get(ures, 0), "id");
        csilk_json_free(ures);

        inst_ids[idx] = mf_im_bot_instance_create(pool, u_ids[idx], "wechat", "ilink");
        assert(inst_ids[idx] > 0);
        char ierr[128] = {0};
        char bot[32], wx[32];
        snprintf(bot, sizeof(bot), "bot_bc_%d", idx);
        snprintf(wx, sizeof(wx), "wx_bc_%d", idx);
        assert(mf_im_bot_instance_activate(pool, inst_ids[idx], bot, wx, ierr, sizeof(ierr)) == 0);

        channel_save_dto_t cdto;
        memset(&cdto, 0, sizeof(cdto));
        snprintf(cdto.channel_type, sizeof(cdto.channel_type), "wechat_ilink");
        snprintf(cdto.channel_name, sizeof(cdto.channel_name), "微信 iLink");
        assert(scheduler_usecase_save_channel(pool, u_ids[idx], &cdto) == 0);
    }

    int64_t bi_job_id =
        mf_scheduler_repo_job_create_builtin(pool,
                                             "Builtin Broadcast Test",
                                             "Verify builtin broadcast to wechat_ilink outbox",
                                             "system_builtin",
                                             "cron",
                                             "{\"cron\":\"0 8 * * *\"}",
                                             "{\"handler\":\"mcp_pool_cleanup\"}",
                                             "user_default",
                                             "{}",
                                             "2099-01-01 00:00:00");
    assert(bi_job_id > 0);
    assert(scheduler_engine_trigger_job_now(bi_job_id, 0, "cron_tick") == 0);

    int64_t bi_log_id = 0;
    int     waited_ms = 0;
    while (waited_ms < 10000) {
        total_logs = 0;
        csilk_json_t* bi_logs =
            mf_scheduler_repo_log_list(pool, 0, true, bi_job_id, 1, 10, &total_logs);
        if (bi_logs && csilk_json_array_size(bi_logs) > 0) {
            csilk_json_t* b0 = csilk_json_array_get(bi_logs, 0);
            const char*   st = csilk_json_get_string(b0, "status");
            const char*   ns = csilk_json_get_string(b0, "notification_status");
            if (st && strcmp(st, "success") == 0 && ns && strcmp(ns, "queued") == 0) {
                bi_log_id = db_get_int(b0, "id");
                csilk_json_free(bi_logs);
                break;
            }
        }
        if (bi_logs) {
            csilk_json_free(bi_logs);
        }
        usleep(20000);
        waited_ms += 20;
    }
    assert(bi_log_id > 0);

    for (int idx = 0; idx < 2; ++idx) {
        csilk_json_t* items = NULL;
        int           code = 0;
        char          err[128] = {0};
        assert(im_push_usecase_gateway_claim(pool,
                                             inst_ids[idx],
                                             true,
                                             "2026-11-25T13:10:00Z",
                                             5,
                                             &items,
                                             &code,
                                             err,
                                             sizeof(err)) == 0);
        assert(items && csilk_json_array_size(items) == 1);
        int64_t pid = db_get_int(csilk_json_array_get(items, 0), "id");
        csilk_json_free(items);
        csilk_json_t* outbox_row = mf_im_push_outbox_get(pool, pid);
        assert(outbox_row && db_get_int(outbox_row, "job_run_log_id") == bi_log_id);
        csilk_json_free(outbox_row);
        assert(im_push_usecase_gateway_ack(
                   pool, inst_ids[idx], pid, "sent", "", 0, &code, err, sizeof(err)) == 0);
    }

    total_logs = 0;
    csilk_json_t* bi_done =
        mf_scheduler_repo_log_list(pool, 0, true, bi_job_id, 1, 10, &total_logs);
    assert(bi_done && csilk_json_array_size(bi_done) > 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(bi_done, 0), "notification_status"),
                  "sent") == 0);
    csilk_json_free(bi_done);

    /* Add disabled user bc_u3 with wechat_ilink -> enqueue failure persists error & rolls up partial */
    assert(csilk_db_exec_param(pool,
                               "INSERT INTO users (username, password) VALUES (?, 'hash')",
                               (const char*[]){"bc_u3", NULL}) == 0);
    csilk_json_t* u3res = csilk_db_query_param_json(
        pool, "SELECT id FROM users WHERE username=? LIMIT 1", (const char*[]){"bc_u3", NULL});
    assert(u3res && csilk_json_array_size(u3res) == 1);
    int64_t u3_id = db_get_int(csilk_json_array_get(u3res, 0), "id");
    csilk_json_free(u3res);

    int64_t inst3_id = mf_im_bot_instance_create(pool, u3_id, "wechat", "ilink");
    assert(inst3_id > 0);
    char ierr3[128] = {0};
    assert(mf_im_bot_instance_activate(
               pool, inst3_id, "bot_bc_2", "wx_bc_2", ierr3, sizeof(ierr3)) == 0);
    assert(mf_im_bot_instance_set_enabled(pool, u3_id, inst3_id, 0) == 0);

    channel_save_dto_t cdto3;
    memset(&cdto3, 0, sizeof(cdto3));
    snprintf(cdto3.channel_type, sizeof(cdto3.channel_type), "wechat_ilink");
    snprintf(cdto3.channel_name, sizeof(cdto3.channel_name), "微信 iLink 3");
    assert(scheduler_usecase_save_channel(pool, u3_id, &cdto3) == 0);

    assert(scheduler_engine_trigger_job_now(bi_job_id, 0, "cron_tick") == 0);
    int64_t bi_log2_id = 0;
    waited_ms = 0;
    while (waited_ms < 10000) {
        total_logs = 0;
        csilk_json_t* bi_logs2 =
            mf_scheduler_repo_log_list(pool, 0, true, bi_job_id, 1, 10, &total_logs);
        if (bi_logs2) {
            for (size_t i = 0; i < csilk_json_array_size(bi_logs2); ++i) {
                csilk_json_t* row = csilk_json_array_get(bi_logs2, i);
                int64_t       lid = db_get_int(row, "id");
                const char*   st = csilk_json_get_string(row, "status");
                const char*   ns = csilk_json_get_string(row, "notification_status");
                if (lid > bi_log_id && st && strcmp(st, "success") == 0 && ns &&
                    strcmp(ns, "queued") == 0) {
                    assert(db_get_int(row, "notif_sync_failed") == 1);
                    const char* em = csilk_json_get_string(row, "error_message");
                    assert(em != NULL && em[0] != '\0');
                    bi_log2_id = lid;
                    break;
                }
            }
            csilk_json_free(bi_logs2);
            if (bi_log2_id > 0) {
                break;
            }
        }
        usleep(20000);
        waited_ms += 20;
    }
    assert(bi_log2_id > 0);

    for (int idx = 0; idx < 2; ++idx) {
        csilk_json_t* items = NULL;
        int           code = 0;
        char          err[128] = {0};
        assert(im_push_usecase_gateway_claim(pool,
                                             inst_ids[idx],
                                             true,
                                             "2026-11-25T13:15:00Z",
                                             5,
                                             &items,
                                             &code,
                                             err,
                                             sizeof(err)) == 0);
        assert(items && csilk_json_array_size(items) == 1);
        int64_t pid = db_get_int(csilk_json_array_get(items, 0), "id");
        csilk_json_free(items);
        csilk_json_t* outbox_row = mf_im_push_outbox_get(pool, pid);
        assert(outbox_row && db_get_int(outbox_row, "job_run_log_id") == bi_log2_id);
        csilk_json_free(outbox_row);
        assert(im_push_usecase_gateway_ack(
                   pool, inst_ids[idx], pid, "sent", "", 0, &code, err, sizeof(err)) == 0);
    }

    total_logs = 0;
    csilk_json_t* bi_part =
        mf_scheduler_repo_log_list(pool, 0, true, bi_job_id, 1, 10, &total_logs);
    assert(bi_part != NULL);
    bool found_partial = false;
    for (size_t i = 0; i < csilk_json_array_size(bi_part); ++i) {
        csilk_json_t* row = csilk_json_array_get(bi_part, i);
        if (db_get_int(row, "id") == bi_log2_id) {
            assert(strcmp(csilk_json_get_string(row, "notification_status"), "partial") == 0);
            const char* em = csilk_json_get_string(row, "error_message");
            assert(em != NULL && em[0] != '\0');
            found_partial = true;
            break;
        }
    }
    assert(found_partial);
    csilk_json_free(bi_part);

    /* 5. Test Engine Stop */
    scheduler_engine_stop();
    assert(scheduler_engine_is_running() == false);
    assert(scheduler_engine_get_ai_jobs_running() == 0);

    /* 6. Test Concurrent Event Publish During Engine Stop (Shutdown Race) */
    for (int cycle = 0; cycle < 5; cycle++) {
        assert(scheduler_engine_start(pool) == 0);

        atomic_bool      stop_flag = false;
        event_race_arg_t arg0 = {.stop_flag = &stop_flag, .start_seq = 10000 + cycle * 100000};
        event_race_arg_t arg1 = {.stop_flag = &stop_flag, .start_seq = 5000000 + cycle * 100000};
        pthread_t        t0;
        pthread_t        t1;
        assert(pthread_create(&t0, NULL, event_race_publisher_thread, &arg0) == 0);
        assert(pthread_create(&t1, NULL, event_race_publisher_thread, &arg1) == 0);

        usleep(5000);
        scheduler_engine_stop();
        usleep(2000);

        atomic_store(&stop_flag, true);
        pthread_join(t0, NULL);
        pthread_join(t1, NULL);

        assert(scheduler_engine_is_running() == false);
        assert(scheduler_engine_get_ai_jobs_running() == 0);
    }

    /* 7. Test system_builtin Admin Privilege Enforcement */
    {
        int64_t non_admin_uid = u_ids[0];
        job_create_dto_t sys_dto;
        memset(&sys_dto, 0, sizeof(sys_dto));
        snprintf(sys_dto.name, sizeof(sys_dto.name), "Unauthorized Builtin");
        snprintf(sys_dto.job_type, sizeof(sys_dto.job_type), "system_builtin");
        snprintf(sys_dto.trigger_type, sizeof(sys_dto.trigger_type), "cron");
        snprintf(sys_dto.trigger_config, sizeof(sys_dto.trigger_config), "{\"cron\":\"0 9 * * *\"}");
        snprintf(sys_dto.payload_config, sizeof(sys_dto.payload_config), "{\"handler\":\"mcp_pool_cleanup\"}");
        snprintf(sys_dto.delivery_channel, sizeof(sys_dto.delivery_channel), "user_default");
        snprintf(sys_dto.delivery_config, sizeof(sys_dto.delivery_config), "{}");

        csilk_json_t* denied_job = NULL;
        assert(scheduler_usecase_job_create(pool, non_admin_uid, false, &sys_dto, &denied_job) == 1004);
        assert(denied_job == NULL);

        /* Invalid job_type is rejected with 1002 */
        job_create_dto_t bad_dto = sys_dto;
        snprintf(bad_dto.job_type, sizeof(bad_dto.job_type), "arbitrary_exec");
        assert(scheduler_usecase_job_create(pool, non_admin_uid, true, &bad_dto, &denied_job) == 1002);

        /* Admin can create, update, toggle, and run_now system_builtin job */
        csilk_json_t* admin_job = NULL;
        assert(scheduler_usecase_job_create(pool, non_admin_uid, true, &sys_dto, &admin_job) == 0);
        assert(admin_job != NULL);
        int64_t admin_sys_job_id = db_get_int(admin_job, "id");
        assert(admin_sys_job_id > 0);
        csilk_json_free(admin_job);

        /* Non-admin owner cannot update, toggle, run_now, or delete a system_builtin job */
        job_update_dto_t up_dto;
        memset(&up_dto, 0, sizeof(up_dto));
        snprintf(up_dto.name, sizeof(up_dto.name), "Hijacked");
        snprintf(up_dto.trigger_type, sizeof(up_dto.trigger_type), "cron");
        assert(scheduler_usecase_job_update(pool, non_admin_uid, false, admin_sys_job_id, &up_dto) == 1004);
        assert(scheduler_usecase_job_toggle(pool, non_admin_uid, false, admin_sys_job_id, false) == 1004);
        assert(scheduler_usecase_job_run_now(pool, non_admin_uid, false, admin_sys_job_id) == 1004);
        assert(scheduler_usecase_job_delete(pool, non_admin_uid, admin_sys_job_id) == 1004);

        /* Admin can update and toggle the system_builtin job */
        assert(scheduler_usecase_job_update(pool, non_admin_uid, true, admin_sys_job_id, &up_dto) == 0);
        assert(scheduler_usecase_job_toggle(pool, non_admin_uid, true, admin_sys_job_id, false) == 0);

        /* Partial update via has_name only must preserve payload_config and trigger_config */
        job_update_dto_t partial_dto;
        memset(&partial_dto, 0, sizeof(partial_dto));
        partial_dto.has_name = true;
        snprintf(partial_dto.name, sizeof(partial_dto.name), "Partial Preserved");
        assert(scheduler_usecase_job_update(pool, non_admin_uid, true, admin_sys_job_id, &partial_dto) == 0);
        csilk_json_t* after_partial =
            mf_scheduler_repo_job_get(pool, non_admin_uid, true, admin_sys_job_id);
        assert(after_partial != NULL);
        assert(strcmp(csilk_json_get_string(after_partial, "name"), "Partial Preserved") == 0);
        assert(strstr(csilk_json_get_string(after_partial, "trigger_config"), "0 9 * * *") != NULL);
        assert(strstr(csilk_json_get_string(after_partial, "payload_config"), "mcp_pool_cleanup") != NULL);
        csilk_json_free(after_partial);
    }

    /* 8. Test cron_expr compatibility and invalid cron validation */
    {
        int64_t uid = u_ids[0];
        job_create_dto_t cron_expr_dto;
        memset(&cron_expr_dto, 0, sizeof(cron_expr_dto));
        snprintf(cron_expr_dto.name, sizeof(cron_expr_dto.name), "Gold Price Brief");
        snprintf(cron_expr_dto.job_type, sizeof(cron_expr_dto.job_type), "ai_prompt");
        snprintf(cron_expr_dto.trigger_type, sizeof(cron_expr_dto.trigger_type), "cron");
        snprintf(cron_expr_dto.trigger_config,
                 sizeof(cron_expr_dto.trigger_config),
                 "{\"cron_expr\":\"0 18 * * 1-5\"}");
        snprintf(cron_expr_dto.payload_config,
                 sizeof(cron_expr_dto.payload_config),
                 "{\"prompt\":\"Gold brief\",\"with_holdings\":false,\"with_web_search\":true}");
        snprintf(cron_expr_dto.delivery_channel, sizeof(cron_expr_dto.delivery_channel), "user_default");
        snprintf(cron_expr_dto.delivery_config, sizeof(cron_expr_dto.delivery_config), "{}");

        csilk_json_t* created = NULL;
        assert(scheduler_usecase_job_create(pool, uid, false, &cron_expr_dto, &created) == 0);
        assert(created != NULL);
        int64_t     compat_job_id = db_get_int(created, "id");
        const char* next_run = csilk_json_get_string(created, "next_run_at");
        assert(compat_job_id > 0);
        assert(next_run != NULL && next_run[0] != '\0');
        csilk_json_free(created);

        job_update_dto_t upd_cron_expr;
        memset(&upd_cron_expr, 0, sizeof(upd_cron_expr));
        upd_cron_expr.has_trigger_config = true;
        snprintf(upd_cron_expr.trigger_config,
                 sizeof(upd_cron_expr.trigger_config),
                 "{\"cron_expr\":\"0 9 * * 1-5\"}");
        assert(scheduler_usecase_job_update(pool, uid, false, compat_job_id, &upd_cron_expr) == 0);

        /* Invalid or empty cron trigger_config is rejected with 1002 */
        job_create_dto_t bad_cron_dto = cron_expr_dto;
        csilk_json_t*    bad_job = NULL;
        snprintf(bad_cron_dto.trigger_config, sizeof(bad_cron_dto.trigger_config), "{\"cron_expr\":\"invalid\"}");
        assert(scheduler_usecase_job_create(pool, uid, false, &bad_cron_dto, &bad_job) == 1002);
        assert(bad_job == NULL);

        snprintf(bad_cron_dto.trigger_config, sizeof(bad_cron_dto.trigger_config), "{}");
        assert(scheduler_usecase_job_create(pool, uid, false, &bad_cron_dto, &bad_job) == 1002);
        assert(bad_job == NULL);
    }

    /* 9. Test concrete result payloads for builtin, structured_report, and ai_prompt */
    {
        assert(scheduler_engine_start(pool) == 0);
        /* 9a. Seed user with investment asset, monthly expense, and DCA plan */
        assert(csilk_db_exec_param(pool,
                                   "INSERT INTO users (username, password) VALUES (?, 'hash')",
                                   (const char*[]){"res_user", NULL}) == 0);
        csilk_json_t* ures = csilk_db_query_param_json(
            pool, "SELECT id FROM users WHERE username=? LIMIT 1", (const char*[]){"res_user", NULL});
        assert(ures && csilk_json_array_size(ures) == 1);
        int64_t ruid = db_get_int(csilk_json_array_get(ures, 0), "id");
        csilk_json_free(ures);

        int64_t rlid = ledger_get_default(pool, ruid);
        assert(rlid > 0);
        char ruid_s[32], rlid_s[32];
        snprintf(ruid_s, sizeof(ruid_s), "%lld", (long long)ruid);
        snprintf(rlid_s, sizeof(rlid_s), "%lld", (long long)rlid);

        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) "
                   "VALUES (?, ?, '基金股票', 'asset', 'fund')",
                   (const char*[]){ruid_s, rlid_s, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO categories (user_id, ledger_id, name, type) "
                   "VALUES (?, ?, '餐饮美食', 'expense')",
                   (const char*[]){ruid_s, rlid_s, NULL}) == 0);

        csilk_json_t* cat_f = csilk_db_query_param_json(
            pool,
            "SELECT id FROM categories WHERE user_id=? AND name='基金股票' LIMIT 1",
            (const char*[]){ruid_s, NULL});
        csilk_json_t* cat_e = csilk_db_query_param_json(
            pool,
            "SELECT id FROM categories WHERE user_id=? AND name='餐饮美食' LIMIT 1",
            (const char*[]){ruid_s, NULL});
        int64_t cat_fund_id = db_get_int(csilk_json_array_get(cat_f, 0), "id");
        int64_t cat_exp_id = db_get_int(csilk_json_array_get(cat_e, 0), "id");
        csilk_json_free(cat_f);
        csilk_json_free(cat_e);

        char cf_s[32], ce_s[32];
        snprintf(cf_s, sizeof(cf_s), "%lld", (long long)cat_fund_id);
        snprintf(ce_s, sizeof(ce_s), "%lld", (long long)cat_exp_id);

        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO assets (user_id, ledger_id, category_id, name, symbol, currency, "
                   "quantity, cost_basis, net_value, current_value) "
                   "VALUES (?, ?, ?, '沪深300ETF', '510300', 'CNY', 10000.0, 45000.0, 5.0, 50000.0)",
                   (const char*[]){ruid_s, rlid_s, cf_s, NULL}) == 0);

        csilk_json_t* ares = csilk_db_query_param_json(
            pool,
            "SELECT id FROM assets WHERE user_id=? AND name='沪深300ETF' LIMIT 1",
            (const char*[]){ruid_s, NULL});
        assert(ares && csilk_json_array_size(ares) == 1);
        int64_t raid = db_get_int(csilk_json_array_get(ares, 0), "id");
        csilk_json_free(ares);
        char raid_s[32];
        snprintf(raid_s, sizeof(raid_s), "%lld", (long long)raid);

        time_t    now_t = time(NULL);
        struct tm tm_now;
        localtime_r(&now_t, &tm_now);
        char today_ymd[16];
        strftime(today_ymd, sizeof(today_ymd), "%Y-%m-%d", &tm_now);

        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO daily_expenses (user_id, ledger_id, category_id, asset_id, "
                   "expense_type, amount, currency, expense_date) "
                   "VALUES (?, ?, ?, ?, 'expense', 320.50, 'CNY', ?)",
                   (const char*[]){ruid_s, rlid_s, ce_s, raid_s, today_ymd, NULL}) == 0);

        /* Activate wechat_ilink channel for res_user to capture actual outbox push content */
        int64_t rinst = mf_im_bot_instance_create(pool, ruid, "wechat", "ilink");
        assert(rinst > 0);
        char rierr[128] = {0};
        assert(mf_im_bot_instance_activate(pool, rinst, "bot_res", "wx_res", rierr, sizeof(rierr)) ==
               0);
        channel_save_dto_t rcdto;
        memset(&rcdto, 0, sizeof(rcdto));
        snprintf(rcdto.channel_type, sizeof(rcdto.channel_type), "wechat_ilink");
        snprintf(rcdto.channel_name, sizeof(rcdto.channel_name), "微信 iLink");
        assert(scheduler_usecase_save_channel(pool, ruid, &rcdto) == 0);

        /* 9b. ai_news_digest pushes actual market_news_digests title, macro_summary & sectors */
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO market_news_digests (digest_date, title, macro_summary, "
                   "sector_impacts, sources, model_used, token_cost) "
                   "VALUES (?, '每日市场脉搏 — 测试', '## 市场宏观主线\n黄金与科技板块共振走强', "
                   "'[{\"sector\":\"黄金/贵金属\",\"trend\":\"利好\",\"reason\":\"国际金价创历史新高\"}]', "
                   "'[]', 'test', 0.0)",
                   (const char*[]){today_ymd, NULL}) == 0);

        int64_t news_job_id = mf_scheduler_repo_job_create(
            pool,
            ruid,
            "AI 每日金融快讯测试",
            "",
            "system_builtin",
            "cron",
            "{\"cron\":\"0 8 * * *\"}",
            "{\"handler\":\"ai_news_digest\"}",
            "user_default",
            "{}",
            "");
        assert(news_job_id > 0);
        assert(scheduler_engine_trigger_job_now(news_job_id, ruid, "manual_invoke") == 0);

        csilk_json_t* news_items = NULL;
        for (int w = 0; w < 500; ++w) {
            int  code = 0;
            char err[128] = {0};
            if (im_push_usecase_gateway_claim(
                    pool, rinst, true, "2026-12-02T17:00:00Z", 5, &news_items, &code, err,
                    sizeof(err)) == 0 &&
                news_items && csilk_json_array_size(news_items) > 0) {
                break;
            }
            if (news_items) {
                csilk_json_free(news_items);
                news_items = NULL;
            }
            usleep(20000);
        }
        assert(news_items && csilk_json_array_size(news_items) == 1);
        csilk_json_t* n0 = csilk_json_array_get(news_items, 0);
        const char*   ncontent = csilk_json_get_string(n0, "content");
        int64_t       npid = db_get_int(n0, "id");
        assert(ncontent != NULL);
        assert(strstr(ncontent, "黄金与科技板块共振走强") != NULL);
        assert(strstr(ncontent, "黄金/贵金属") != NULL);
        assert(strstr(ncontent, "大模型已提炼核心要点与市场情绪指数") == NULL);
        csilk_json_free(news_items);
        {
            int  code = 0;
            char err[128] = {0};
            assert(im_push_usecase_gateway_ack(
                       pool, rinst, npid, "sent", "", 0, &code, err, sizeof(err)) == 0);
        }

        int64_t       nlt = 0;
        csilk_json_t* nlogs = mf_scheduler_repo_log_list(pool, ruid, false, news_job_id, 1, 10, &nlt);
        assert(nlogs && csilk_json_array_size(nlogs) >= 1);
        const char* nlog_sum = csilk_json_get_string(csilk_json_array_get(nlogs, 0), "output_summary");
        assert(nlog_sum && strstr(nlog_sum, "黄金与科技板块共振走强") != NULL);
        csilk_json_free(nlogs);

        /* 9c. structured_report pushes actual holdings and monthly cashflow figures */
        int64_t sr_job_id = mf_scheduler_repo_job_create(
            pool,
            ruid,
            "盘后资产报表测试",
            "",
            "structured_report",
            "cron",
            "{\"cron\":\"0 18 * * 1-5\"}",
            "{\"report_type\":\"daily_closing_report\",\"include_positions\":true,"
            "\"include_cashflow\":true}",
            "user_default",
            "{}",
            "");
        assert(sr_job_id > 0);
        assert(scheduler_engine_trigger_job_now(sr_job_id, ruid, "manual_invoke") == 0);

        csilk_json_t* sr_items = NULL;
        for (int w = 0; w < 500; ++w) {
            int  code = 0;
            char err[128] = {0};
            if (im_push_usecase_gateway_claim(
                    pool, rinst, true, "2026-12-02T17:01:00Z", 5, &sr_items, &code, err,
                    sizeof(err)) == 0 &&
                sr_items && csilk_json_array_size(sr_items) > 0) {
                break;
            }
            if (sr_items) {
                csilk_json_free(sr_items);
                sr_items = NULL;
            }
            usleep(20000);
        }
        assert(sr_items && csilk_json_array_size(sr_items) == 1);
        csilk_json_t* s0 = csilk_json_array_get(sr_items, 0);
        const char*   scontent = csilk_json_get_string(s0, "content");
        int64_t       spid = db_get_int(s0, "id");
        assert(scontent != NULL);
        assert(strstr(scontent, "沪深300ETF") != NULL);
        assert(strstr(scontent, "50000.00") != NULL);
        assert(strstr(scontent, "320.50") != NULL);
        assert(strstr(scontent, "详见 Web 控制台报表中心") == NULL);
        csilk_json_free(sr_items);
        {
            int  code = 0;
            char err[128] = {0};
            assert(im_push_usecase_gateway_ack(
                       pool, rinst, spid, "sent", "", 0, &code, err, sizeof(err)) == 0);
        }

        /* 9d. global_indices_sync & forex_rates_sync pure-DB formatters include real quotes */
        assert(mf_market_repo_upsert_index(pool, "000001.SS", "上证指数", "cn", "🇨🇳", 3250.12,
                                           43.25, 1.35, 3206.87, 3210.0, 3255.0, 3205.0, "CNY",
                                           "2026-12-02 15:00:00", "[]") == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT OR REPLACE INTO exchange_rate_history "
                   "(base_currency, target_currency, rate_date, rate) "
                   "VALUES ('CNY', 'USD', '2026-12-02', 7.2450)",
                   (const char*[]){NULL}) == 0);

        char fmt_md[4096];
        char fmt_sum[512];
        assert(mf_sched_format_indices_markdown(
                   pool, "manual_invoke", "2026-12-02 15:00:00", 1, fmt_md, sizeof(fmt_md), fmt_sum,
                   sizeof(fmt_sum)) >= 1);
        assert(strstr(fmt_md, "上证指数") != NULL);
        assert(strstr(fmt_md, "3250.12") != NULL);
        assert(strstr(fmt_md, "+1.35%") != NULL);

        assert(mf_sched_format_forex_markdown(
                   pool, "manual_invoke", "2026-12-02 15:00:00", fmt_md, sizeof(fmt_md), fmt_sum,
                   sizeof(fmt_sum)) >= 1);
        assert(strstr(fmt_md, "USD/CNY") != NULL);
        assert(strstr(fmt_md, "7.2450") != NULL);

        /* 9e. dca_plan_trigger renders due pending DCA plan details */
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO dca_plans (user_id, ledger_id, name, target_asset_id, "
                   "funding_asset_id, amount, frequency, day_of_period, status) "
                   "VALUES (?, ?, '宽基定投计划', ?, ?, 1000.0, 'monthly', ?, 'active')",
                   (const char*[]){ruid_s, rlid_s, raid_s, raid_s, "1", NULL}) == 0);
        csilk_json_t* dpres = csilk_db_query_param_json(
            pool, "SELECT id FROM dca_plans WHERE user_id=? LIMIT 1", (const char*[]){ruid_s, NULL});
        assert(dpres && csilk_json_array_size(dpres) == 1);
        char dpid_s[32];
        snprintf(dpid_s, sizeof(dpid_s), "%lld",
                 (long long)db_get_int(csilk_json_array_get(dpres, 0), "id"));
        csilk_json_free(dpres);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO dca_executions (plan_id, user_id, period_date, planned_amount, status) "
                   "VALUES (?, ?, ?, 1000.0, 'pending')",
                   (const char*[]){dpid_s, ruid_s, today_ymd, NULL}) == 0);

        mf_sched_build_builtin_result(pool, "dca_plan_trigger", ruid, "manual_invoke",
                                      "2026-12-02 00:00:00", fmt_md, sizeof(fmt_md), fmt_sum,
                                      sizeof(fmt_sum));
        assert(strstr(fmt_md, "宽基定投计划") != NULL);
        assert(strstr(fmt_md, "1000.00") != NULL);

        /* 9f. Unconfigured ai_prompt must not fabricate fake healthy conclusion */
        int64_t ai_unconf_id = mf_scheduler_repo_job_create(
            pool,
            ruid,
            "AI 未配置诚实提示测试",
            "",
            "ai_prompt",
            "cron",
            "{\"cron\":\"0 9 * * *\"}",
            "{\"prompt\":\"获取最新黄金行情\",\"with_holdings\":false,\"with_web_search\":false}",
            "user_default",
            "{}",
            "");
        assert(ai_unconf_id > 0);
        assert(scheduler_engine_trigger_job_now(ai_unconf_id, ruid, "manual_invoke") == 0);

        csilk_json_t* ai_items = NULL;
        for (int w = 0; w < 500; ++w) {
            int  code = 0;
            char err[128] = {0};
            if (im_push_usecase_gateway_claim(
                    pool, rinst, true, "2026-12-02T17:02:00Z", 5, &ai_items, &code, err,
                    sizeof(err)) == 0 &&
                ai_items && csilk_json_array_size(ai_items) > 0) {
                break;
            }
            if (ai_items) {
                csilk_json_free(ai_items);
                ai_items = NULL;
            }
            usleep(20000);
        }
        assert(ai_items && csilk_json_array_size(ai_items) == 1);
        const char* aicontent = csilk_json_get_string(csilk_json_array_get(ai_items, 0), "content");
        assert(aicontent != NULL);
        assert(strstr(aicontent, "未配置可用的 AI 模型服务商或 API Key") != NULL);
        assert(strstr(aicontent, "未发现异常系统性风险") == NULL);
        csilk_json_free(ai_items);
        scheduler_engine_stop();
    }

    csilk_db_pool_free(pool);
    printf("=== Scheduler Engine Unit Tests Passed! ===\n");
    return 0;
}
