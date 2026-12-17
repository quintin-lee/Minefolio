#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "csilk/csilk.h"
#include "csilk/drivers/db.h"
#include "csilk/drivers/db/migration.h"
#include "application/scheduler/usecases.h"
#include "common/db.h"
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

int
main(void)
{
    printf("=== Starting Scheduler Repository Unit Tests ===\n");
    csilk_db_init();

    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", ":memory:");
    assert(pool != NULL);

    csilk_migration_engine_t* engine = NULL;
    assert(csilk_migration_engine_new(pool, get_migrations_path(), &engine) == 0 && engine != NULL);
    int applied = 0;
    assert(csilk_migration_apply(engine, &applied) == 0);
    csilk_migration_engine_free(engine);

    /* 1. Test Job Create */
    int64_t job_id = mf_scheduler_repo_job_create(
        pool,
        1, /* user_id */
        "AI Daily Digest",
        "Summarize US market",
        "ai_prompt",
        "cron",
        "{\"cron\":\"0 5 * * *\"}",
        "{\"prompt\":\"Summarize my portfolio\",\"with_holdings\":true}",
        "user_default",
        "{}",
        "2026-11-19 05:00:00");
    assert(job_id > 0);

    /* 2. Test Job Get (verify numeric JSON typing for flags & IDs) */
    csilk_json_t* job = mf_scheduler_repo_job_get(pool, 1, false, job_id);
    assert(job != NULL);
    assert(strcmp(csilk_json_get_string(job, "name"), "AI Daily Digest") == 0);
    assert(strcmp(csilk_json_get_string(job, "job_type"), "ai_prompt") == 0);
    assert(!csilk_json_is_string(csilk_json_get(job, "id")));
    assert(!csilk_json_is_string(csilk_json_get(job, "user_id")));
    assert(!csilk_json_is_string(csilk_json_get(job, "enabled")));
    assert(!csilk_json_is_string(csilk_json_get(job, "is_builtin")));
    assert(db_get_int(job, "enabled") == 1);
    assert(db_get_int(job, "is_builtin") == 0);
    csilk_json_free(job);

    /* 3. Test Multi-tenancy Isolation: User 2 cannot access user 1's job */
    csilk_json_t* job_u2 = mf_scheduler_repo_job_get(pool, 2, false, job_id);
    assert(job_u2 == NULL);

    /* 4. Test Job List */
    int64_t total = 0;
    csilk_json_t* list = mf_scheduler_repo_job_list(pool, 1, false, 1, 10, &total);
    assert(list != NULL);
    assert(total == 1);
    assert(csilk_json_array_size(list) == 1);
    csilk_json_t* list0 = csilk_json_array_get(list, 0);
    assert(!csilk_json_is_string(csilk_json_get(list0, "is_builtin")));
    assert(db_get_int(list0, "is_builtin") == 0);
    assert(!csilk_json_is_string(csilk_json_get(list0, "enabled")));
    assert(db_get_int(list0, "enabled") == 1);
    csilk_json_free(list);

    /* 4b. Test Builtin Job Create returns numeric is_builtin == 1 */
    int64_t builtin_id = mf_scheduler_repo_job_create_builtin(
        pool,
        "Builtin Type Check",
        "Check numeric is_builtin",
        "system_builtin",
        "cron",
        "{\"cron\":\"0 8 * * *\"}",
        "{\"handler\":\"mcp_pool_cleanup\"}",
        "silent_db",
        "{}",
        "");
    assert(builtin_id > 0);
    csilk_json_t* bi_job = mf_scheduler_repo_job_get(pool, 1, false, builtin_id);
    assert(bi_job != NULL);
    assert(!csilk_json_is_string(csilk_json_get(bi_job, "is_builtin")));
    assert(db_get_int(bi_job, "is_builtin") == 1);
    csilk_json_free(bi_job);

    /* 5. Test Job Update */
    int rc = mf_scheduler_repo_job_update(
        pool,
        1,
        false,
        job_id,
        "AI Daily Digest Updated",
        "Updated desc",
        "cron",
        "{\"cron\":\"0 6 * * *\"}",
        "{\"prompt\":\"New prompt\"}",
        "user_default",
        "{}",
        "2026-11-19 06:00:00");
    assert(rc == 0);

    job = mf_scheduler_repo_job_get(pool, 1, false, job_id);
    assert(job != NULL);
    assert(strcmp(csilk_json_get_string(job, "name"), "AI Daily Digest Updated") == 0);
    csilk_json_free(job);

    /* 6. Test Job Toggle Enabled */
    rc = mf_scheduler_repo_job_set_enabled(pool, 1, false, job_id, false);
    assert(rc == 0);
    job = mf_scheduler_repo_job_get(pool, 1, false, job_id);
    assert(job != NULL);
    assert(db_get_int(job, "enabled") == 0);
    csilk_json_free(job);

    /* 7. Test Job Update Last Run */
    rc = mf_scheduler_repo_job_update_last_run(pool, job_id, "success", 340, "2026-11-20 06:00:00");
    assert(rc == 0);
    job = mf_scheduler_repo_job_get(pool, 1, false, job_id);
    assert(job != NULL);
    assert(strcmp(csilk_json_get_string(job, "last_run_status"), "success") == 0);
    assert(db_get_int(job, "last_run_duration_ms") == 340);
    csilk_json_free(job);

    /* 7b. Test Job Init Next Run (conditional, never clobbers last_run_*) */
    int64_t empty_job_id = mf_scheduler_repo_job_create(
        pool,
        1,
        "Empty Next Run Job",
        "Verify init_next_run race safety",
        "ai_prompt",
        "cron",
        "{\"cron\":\"0 8 * * *\"}",
        "{\"prompt\":\"Morning check\"}",
        "silent_db",
        "{}",
        "");
    assert(empty_job_id > 0);
    assert(mf_scheduler_repo_job_init_next_run(pool, 0, "2026-11-21 08:00:00") == -1);
    assert(mf_scheduler_repo_job_init_next_run(pool, empty_job_id, "") == -1);
    assert(mf_scheduler_repo_job_init_next_run(pool, empty_job_id, "2026-11-21 08:00:00") == 0);

    job = mf_scheduler_repo_job_get(pool, 1, false, empty_job_id);
    assert(job != NULL);
    assert(strcmp(csilk_json_get_string(job, "next_run_at"), "2026-11-21 08:00:00") == 0);
    assert(strcmp(csilk_json_get_string(job, "last_run_status"), "") == 0);
    assert(strcmp(csilk_json_get_string(job, "last_run_at"), "") == 0);
    csilk_json_free(job);

    assert(mf_scheduler_repo_job_update_last_run(
               pool, empty_job_id, "success", 120, "2026-11-22 08:00:00") == 0);
    /* Stale scheduler-loop init must not overwrite next_run_at or last_run_* */
    assert(mf_scheduler_repo_job_init_next_run(pool, empty_job_id, "2026-11-21 08:00:00") == 0);
    job = mf_scheduler_repo_job_get(pool, 1, false, empty_job_id);
    assert(job != NULL);
    assert(strcmp(csilk_json_get_string(job, "next_run_at"), "2026-11-22 08:00:00") == 0);
    assert(strcmp(csilk_json_get_string(job, "last_run_status"), "success") == 0);
    assert(db_get_int(job, "last_run_duration_ms") == 120);
    csilk_json_free(job);
    assert(mf_scheduler_repo_job_delete(pool, 1, empty_job_id) == 0);

    /* 8. Test User Notification Channel */
    csilk_json_t* ch = mf_scheduler_repo_get_user_channel(pool, 1);
    assert(ch == NULL); /* not created yet */

    rc = mf_scheduler_repo_save_user_channel(pool, 1, "serverchan", "My WeChat", "https://sctapi.ftqq.com", "SCT_SECRET_KEY");
    assert(rc == 0);

    ch = mf_scheduler_repo_get_user_channel(pool, 1);
    assert(ch != NULL);
    assert(strcmp(csilk_json_get_string(ch, "channel_type"), "serverchan") == 0);
    assert(strcmp(csilk_json_get_string(ch, "secret_key"), "SCT_SECRET_KEY") == 0);
    csilk_json_free(ch);

    /* Test updating user channel */
    rc = mf_scheduler_repo_save_user_channel(pool, 1, "pushdeer", "My WeChat 2", "", "PDU12345");
    assert(rc == 0);
    ch = mf_scheduler_repo_get_user_channel(pool, 1);
    assert(ch != NULL);
    assert(strcmp(csilk_json_get_string(ch, "channel_type"), "pushdeer") == 0);
    assert(strcmp(csilk_json_get_string(ch, "secret_key"), "PDU12345") == 0);
    csilk_json_free(ch);

    /* 9. Test Job Run Logs */
    int64_t log_id = mf_scheduler_repo_log_create(pool, job_id, 1, "cron_tick");
    assert(log_id > 0);

    rc = mf_scheduler_repo_log_complete(pool, log_id, "success", 280, "Brief generated OK", "", "sent");
    assert(rc == 0);

    int64_t log_total = 0;
    csilk_json_t* logs = mf_scheduler_repo_log_list(pool, 1, false, job_id, 1, 10, &log_total);
    assert(logs != NULL);
    assert(log_total == 1);
    assert(csilk_json_array_size(logs) == 1);
    csilk_json_t* l0 = csilk_json_array_get(logs, 0);
    assert(!csilk_json_is_string(csilk_json_get(l0, "id")));
    assert(!csilk_json_is_string(csilk_json_get(l0, "job_id")));
    assert(!csilk_json_is_string(csilk_json_get(l0, "duration_ms")));
    assert(db_get_int(l0, "duration_ms") == 280);
    assert(strcmp(csilk_json_get_string(l0, "status"), "success") == 0);
    assert(strcmp(csilk_json_get_string(l0, "output_summary"), "Brief generated OK") == 0);
    assert(strcmp(csilk_json_get_string(l0, "notification_status"), "sent") == 0);
    csilk_json_free(logs);

    /* 9b. Test Job Run Log Retention Prune */
    assert(mf_scheduler_repo_log_prune(NULL, 30) == -1);
    assert(scheduler_usecase_prune_old_logs(NULL) == -1);

    unsetenv("MINEFOLIO_SCHEDULER_LOG_RETENTION_DAYS");
    assert(mf_scheduler_log_retention_days() == 30);
    setenv("MINEFOLIO_SCHEDULER_LOG_RETENTION_DAYS", "14", 1);
    assert(mf_scheduler_log_retention_days() == 14);
    setenv("MINEFOLIO_SCHEDULER_LOG_RETENTION_DAYS", "0", 1);
    assert(mf_scheduler_log_retention_days() == 30);
    setenv("MINEFOLIO_SCHEDULER_LOG_RETENTION_DAYS", "abc", 1);
    assert(mf_scheduler_log_retention_days() == 30);
    setenv("MINEFOLIO_SCHEDULER_LOG_RETENTION_DAYS", "14abc", 1);
    assert(mf_scheduler_log_retention_days() == 30);
    setenv("MINEFOLIO_SCHEDULER_LOG_RETENTION_DAYS", "99999", 1);
    assert(mf_scheduler_log_retention_days() == 3650);
    unsetenv("MINEFOLIO_SCHEDULER_LOG_RETENTION_DAYS");

    int64_t old_log_id = mf_scheduler_repo_log_create(pool, job_id, 1, "cron_tick");
    int64_t recent_log_id = mf_scheduler_repo_log_create(pool, job_id, 1, "cron_tick");
    assert(old_log_id > 0 && recent_log_id > 0);
    char old_lid_s[32], recent_lid_s[32];
    snprintf(old_lid_s, sizeof(old_lid_s), "%lld", (long long)old_log_id);
    snprintf(recent_lid_s, sizeof(recent_lid_s), "%lld", (long long)recent_log_id);
    assert(csilk_db_exec_param(
               pool,
               "UPDATE job_run_logs SET started_at = datetime('now', '-31 days') WHERE id = ?",
               (const char*[]){old_lid_s, NULL}) == 0);
    assert(csilk_db_exec_param(
               pool,
               "UPDATE job_run_logs SET started_at = datetime('now', '-5 days') WHERE id = ?",
               (const char*[]){recent_lid_s, NULL}) == 0);

    logs = mf_scheduler_repo_log_list(pool, 1, false, job_id, 1, 10, &log_total);
    assert(logs != NULL && log_total == 3);
    csilk_json_free(logs);

    assert(mf_scheduler_repo_log_prune(pool, 30) == 0);
    logs = mf_scheduler_repo_log_list(pool, 1, false, job_id, 1, 10, &log_total);
    assert(logs != NULL && log_total == 2);
    csilk_json_free(logs);

    int64_t stale_log_id = mf_scheduler_repo_log_create(pool, job_id, 1, "cron_tick");
    assert(stale_log_id > 0);
    char stale_lid_s[32];
    snprintf(stale_lid_s, sizeof(stale_lid_s), "%lld", (long long)stale_log_id);
    assert(csilk_db_exec_param(
               pool,
               "UPDATE job_run_logs SET started_at = datetime('now', '-45 days') WHERE id = ?",
               (const char*[]){stale_lid_s, NULL}) == 0);

    assert(scheduler_usecase_prune_old_logs(pool) == 0);
    logs = mf_scheduler_repo_log_list(pool, 1, false, job_id, 1, 10, &log_total);
    assert(logs != NULL && log_total == 2);
    csilk_json_free(logs);

    int64_t throttled_log_id = mf_scheduler_repo_log_create(pool, job_id, 1, "cron_tick");
    assert(throttled_log_id > 0);
    char throttled_lid_s[32];
    snprintf(throttled_lid_s, sizeof(throttled_lid_s), "%lld", (long long)throttled_log_id);
    assert(csilk_db_exec_param(
               pool,
               "UPDATE job_run_logs SET started_at = datetime('now', '-45 days') WHERE id = ?",
               (const char*[]){throttled_lid_s, NULL}) == 0);

    /* Second call within 3600s window must be throttled */
    assert(scheduler_usecase_prune_old_logs(pool) == 0);
    logs = mf_scheduler_repo_log_list(pool, 1, false, job_id, 1, 10, &log_total);
    assert(logs != NULL && log_total == 3);
    csilk_json_free(logs);

    assert(mf_scheduler_repo_log_prune(pool, 30) == 0);
    logs = mf_scheduler_repo_log_list(pool, 1, false, job_id, 1, 10, &log_total);
    assert(logs != NULL && log_total == 2);
    csilk_json_free(logs);

    /* 10. Test Job Delete */
    rc = mf_scheduler_repo_job_delete(pool, 1, job_id);
    assert(rc == 0);

    job = mf_scheduler_repo_job_get(pool, 1, false, job_id);
    assert(job == NULL);

    csilk_db_pool_free(pool);
    printf("=== Scheduler Repository Unit Tests Passed! ===\n");
    return 0;
}
