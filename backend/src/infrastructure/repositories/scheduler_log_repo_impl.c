#include "infrastructure/repositories/scheduler_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "scheduler_repo_impl_internal.h"

static const char* const k_log_int_keys[] = {
    "id", "job_id", "user_id", "duration_ms", "notif_sync_sent", "notif_sync_failed"};
static const char* const k_log_str_keys[] = {"started_at",
                                             "completed_at",
                                             "status",
                                             "trigger_reason",
                                             "output_summary",
                                             "error_message",
                                             "notification_status"};

csilk_json_t*
mf_scheduler_repo_get_user_channel(csilk_db_pool_t* pool, int64_t user_id)
{
    if (!pool || user_id <= 0) {
        return NULL;
    }
    csilk_db_pool_t* db_pool = pool;

    const char*   sql = "SELECT * FROM user_notification_channels WHERE user_id = ? LIMIT 1";
    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool, sql, (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    if (!res) {
        return NULL;
    }

    if (csilk_json_array_size(res) == 0) {
        csilk_json_free(res);
        return NULL;
    }

    csilk_json_t* row = csilk_json_array_get(res, 0);
    csilk_json_t* item = csilk_json_copy(row);
    csilk_json_free(res);
    return item;
}

int
mf_scheduler_repo_save_user_channel(csilk_db_pool_t* pool,
                                    int64_t          user_id,
                                    const char*      channel_type,
                                    const char*      channel_name,
                                    const char*      webhook_url,
                                    const char*      secret_key)
{
    if (!pool || user_id <= 0 || !channel_type) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    csilk_json_t* existing = mf_scheduler_repo_get_user_channel(pool, user_id);
    int           rc = 0;
    if (existing) {
        csilk_json_free(existing);
        const char* sql =
            "UPDATE user_notification_channels SET channel_type = ?, channel_name = ?, webhook_url "
            "= ?, "
            "secret_key = ?, is_active = 1, updated_at = CURRENT_TIMESTAMP WHERE user_id = ?";
        rc = csilk_db_exec_param_typed(
            db_pool,
            sql,
            (const csilk_db_param_t[]){db_param_text(channel_type),
                                       db_param_text(channel_name ? channel_name : "个人微信"),
                                       db_param_text(webhook_url ? webhook_url : ""),
                                       db_param_text(secret_key ? secret_key : ""),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()});
    } else {
        const char* sql = "INSERT INTO user_notification_channels (user_id, channel_type, "
                          "channel_name, webhook_url, secret_key, is_active) "
                          "VALUES (?, ?, ?, ?, ?, 1)";
        rc = csilk_db_exec_param_typed(
            db_pool,
            sql,
            (const csilk_db_param_t[]){db_param_i64(user_id),
                                       db_param_text(channel_type),
                                       db_param_text(channel_name ? channel_name : "个人微信"),
                                       db_param_text(webhook_url ? webhook_url : ""),
                                       db_param_text(secret_key ? secret_key : ""),
                                       csilk_db_params_end()});
    }

    return rc;
}

csilk_json_t*
mf_scheduler_repo_list_active_channels(csilk_db_pool_t* pool)
{
    if (!pool) {
        return NULL;
    }
    return csilk_db_query_json(
        pool,
        "SELECT * FROM user_notification_channels "
        "WHERE is_active = 1 AND channel_type != 'none' ORDER BY user_id ASC");
}

int64_t
mf_scheduler_repo_log_create(csilk_db_pool_t* pool,
                             int64_t          job_id,
                             int64_t          user_id,
                             const char*      trigger_reason)
{
    if (!pool || job_id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    const char* sql =
        "INSERT INTO job_run_logs (job_id, user_id, status, trigger_reason, notification_status) "
        "VALUES (?, ?, 'running', ?, 'none') RETURNING id";

    csilk_json_t* res = csilk_db_query_param_json_typed(
        db_pool,
        sql,
        (const csilk_db_param_t[]){db_param_i64(job_id),
                                   db_param_i64(user_id),
                                   db_param_text(trigger_reason ? trigger_reason : "manual_invoke"),
                                   csilk_db_params_end()});
    if (!res) {
        return -1;
    }

    int64_t new_id = -1;
    if (csilk_json_array_size(res) > 0) {
        csilk_json_t* row = csilk_json_array_get(res, 0);
        new_id = db_get_int(row, "id");
    }
    csilk_json_free(res);
    return new_id;
}

int
mf_scheduler_repo_log_complete(csilk_db_pool_t* pool,
                               int64_t          log_id,
                               const char*      status,
                               int              duration_ms,
                               const char*      output_summary,
                               const char*      error_msg,
                               const char*      notif_status)
{
    if (!pool || log_id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    char now_str[64];
    mf_scheduler_repo_get_now_str(now_str, sizeof(now_str));

    const char* sql = "UPDATE job_run_logs SET completed_at = ?, status = ?, duration_ms = ?, "
                      "output_summary = ?, "
                      "error_message = ?, notification_status = ? WHERE id = ?";

    return csilk_db_exec_param_typed(
        db_pool,
        sql,
        (const csilk_db_param_t[]){db_param_text(now_str),
                                   db_param_text(status ? status : "success"),
                                   db_param_i64(duration_ms),
                                   db_param_text(output_summary ? output_summary : ""),
                                   db_param_text(error_msg ? error_msg : ""),
                                   db_param_text(notif_status ? notif_status : "none"),
                                   db_param_i64(log_id),
                                   csilk_db_params_end()});
}

int
mf_scheduler_repo_log_set_sync_counts(csilk_db_pool_t* pool,
                                      int64_t          log_id,
                                      int              sync_sent,
                                      int              sync_failed)
{
    if (!pool || log_id <= 0) {
        return -1;
    }
    int eff_sent = sync_sent < 0 ? 0 : sync_sent;
    int eff_fail = sync_failed < 0 ? 0 : sync_failed;
    return csilk_db_exec_param_typed(
        pool,
        "UPDATE job_run_logs SET notif_sync_sent = ?, notif_sync_failed = ? WHERE id = ?",
        (const csilk_db_param_t[]){db_param_i64(eff_sent),
                                   db_param_i64(eff_fail),
                                   db_param_i64(log_id),
                                   csilk_db_params_end()});
}

int
mf_scheduler_repo_log_update_notif(csilk_db_pool_t* pool,
                                   int64_t          log_id,
                                   const char*      notif_status,
                                   const char*      error_msg)
{
    if (!pool || log_id <= 0 || !notif_status || !notif_status[0]) {
        return -1;
    }
    return csilk_db_exec_param_typed(
        pool,
        "UPDATE job_run_logs SET notification_status = ?, error_message = ? WHERE id = ?",
        (const csilk_db_param_t[]){db_param_text(notif_status),
                                   db_param_text(error_msg ? error_msg : ""),
                                   db_param_i64(log_id),
                                   csilk_db_params_end()});
}

int
mf_scheduler_log_retention_days(void)
{
    const char* env_v = getenv("MINEFOLIO_SCHEDULER_LOG_RETENTION_DAYS");
    if (!env_v || !env_v[0]) {
        return 30;
    }
    errno = 0;
    char* endp = NULL;
    long  parsed = strtol(env_v, &endp, 10);
    if (endp == env_v || *endp != '\0' || parsed <= 0) {
        return 30;
    }
    if (errno == ERANGE || parsed > 3650) {
        return 3650;
    }
    return (int)parsed;
}

int
mf_scheduler_repo_log_prune(csilk_db_pool_t* pool, int retention_days)
{
    if (!pool) {
        return -1;
    }
    int days = (retention_days > 0) ? retention_days : mf_scheduler_log_retention_days();
    if (days > 3650) {
        days = 3650;
    }

    time_t    cutoff_t = time(NULL) - (time_t)days * 86400;
    struct tm cutoff_tm;
    gmtime_r(&cutoff_t, &cutoff_tm);
    char cutoff[32];
    strftime(cutoff, sizeof(cutoff), "%Y-%m-%d %H:%M:%S", &cutoff_tm);

    const char* sql = db_is_postgres()
                          ? "DELETE FROM job_run_logs WHERE started_at < CAST(? AS TIMESTAMP)"
                          : "DELETE FROM job_run_logs WHERE started_at < ?";

    return csilk_db_exec_param(pool, sql, (const char*[]){cutoff, NULL});
}

csilk_json_t*
mf_scheduler_repo_log_list(csilk_db_pool_t* pool,
                           int64_t          user_id,
                           bool             is_admin,
                           int64_t          job_id,
                           int64_t          page,
                           int64_t          page_size,
                           int64_t*         out_total)
{
    if (!pool) {
        return NULL;
    }
    csilk_db_pool_t* db_pool = pool;

    if (page < 1) {
        page = 1;
    }
    if (page_size < 1) {
        page_size = 20;
    }
    int64_t offset = (page - 1) * page_size;

    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    if (job_id > 0 && !is_admin) {
        mf_sql_clause_append(&where, " WHERE job_id = ? AND user_id = ?");
        mf_sql_clause_bind_i64(&where, job_id);
        mf_sql_clause_bind_i64(&where, user_id);
    } else if (job_id > 0) {
        mf_sql_clause_append(&where, " WHERE job_id = ?");
        mf_sql_clause_bind_i64(&where, job_id);
    } else if (!is_admin) {
        mf_sql_clause_append(&where, " WHERE user_id = ?");
        mf_sql_clause_bind_i64(&where, user_id);
    }
    if (!mf_sql_clause_ok(&where)) {
        return NULL;
    }

    if (out_total) {
        *out_total = 0;
        char             cnt_buf[256];
        mf_sql_builder_t cnt_qb;
        mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));
        mf_sql_append(&cnt_qb, "SELECT COUNT(*) as total FROM job_run_logs");
        mf_sql_append_clause(&cnt_qb, &where);
        if (!mf_sql_ok(&cnt_qb)) {
            return NULL;
        }
        csilk_json_t* cres =
            csilk_db_query_param_json(db_pool, mf_sql_str(&cnt_qb), mf_sql_params(&cnt_qb));
        if (cres) {
            if (csilk_json_array_size(cres) > 0) {
                csilk_json_t* crow = csilk_json_array_get(cres, 0);
                *out_total = db_get_int(crow, "total");
            }
            csilk_json_free(cres);
        }
    }

    char             list_buf[256];
    mf_sql_builder_t list_qb;
    mf_sql_init(&list_qb, list_buf, sizeof(list_buf));
    mf_sql_append(&list_qb, "SELECT * FROM job_run_logs");
    mf_sql_append_clause(&list_qb, &where);
    mf_sql_append(&list_qb, " ORDER BY started_at DESC, id DESC LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&list_qb, page_size);
    mf_sql_bind_i64(&list_qb, offset);
    if (!mf_sql_ok(&list_qb)) {
        return NULL;
    }

    csilk_json_t* raw =
        csilk_db_query_param_json(db_pool, mf_sql_str(&list_qb), mf_sql_params(&list_qb));
    return mf_scheduler_normalize_row_array(raw,
                                            k_log_int_keys,
                                            sizeof(k_log_int_keys) / sizeof(k_log_int_keys[0]),
                                            k_log_str_keys,
                                            sizeof(k_log_str_keys) / sizeof(k_log_str_keys[0]));
}

int64_t
scheduler_repo_count_active(csilk_db_pool_t* pool, int64_t user_id)
{
    if (!pool) {
        return 0;
    }
    const char* sql =
        "SELECT COUNT(*) as cnt FROM scheduled_jobs WHERE enabled = 1 AND (user_id = ? "
        "OR is_builtin = 1)";
    int64_t       active_jobs = 0;
    csilk_json_t* ares = csilk_db_query_param_json_typed(
        pool, sql, (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
    if (ares) {
        if (csilk_json_array_size(ares) > 0) {
            active_jobs = db_get_int(csilk_json_array_get(ares, 0), "cnt");
        }
        csilk_json_free(ares);
    }
    return active_jobs;
}

int64_t
scheduler_repo_count_runs_today(csilk_db_pool_t* pool, int64_t user_id, const char* today_start)
{
    if (!pool) {
        return 0;
    }
    const char* sql = "SELECT COUNT(*) as cnt FROM job_run_logs WHERE (user_id = ? OR user_id = 0) "
                      "AND started_at >= ?";
    int64_t     today_runs = 0;
    csilk_json_t* rres = csilk_db_query_param_json_typed(
        pool,
        sql,
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(today_start), csilk_db_params_end()});
    if (rres) {
        if (csilk_json_array_size(rres) > 0) {
            today_runs = db_get_int(csilk_json_array_get(rres, 0), "cnt");
        }
        csilk_json_free(rres);
    }
    return today_runs;
}

int
scheduler_repo_get_next_run(csilk_db_pool_t* pool,
                            int64_t          user_id,
                            const char*      now_str,
                            char*            out_name,
                            size_t           name_sz,
                            char*            out_time,
                            size_t           time_sz)
{
    if (!pool) {
        return -1;
    }
    const char* sql =
        "SELECT name, next_run_at FROM scheduled_jobs WHERE enabled = 1 AND (user_id = "
        "? OR is_builtin = 1) AND next_run_at > ? ORDER BY next_run_at ASC LIMIT 1";
    csilk_json_t* nres = csilk_db_query_param_json_typed(
        pool,
        sql,
        (const csilk_db_param_t[]){
            db_param_i64(user_id), db_param_text(now_str), csilk_db_params_end()});
    if (nres) {
        if (csilk_json_array_size(nres) > 0) {
            csilk_json_t* nrow = csilk_json_array_get(nres, 0);
            const char*   sname = csilk_json_get_string(nrow, "name");
            const char*   stime = csilk_json_get_string(nrow, "next_run_at");
            if (sname && out_name && name_sz > 0) {
                snprintf(out_name, name_sz, "%s", sname);
            }
            if (stime && out_time && time_sz > 0) {
                snprintf(out_time, time_sz, "%s", stime);
            }
        }
        csilk_json_free(nres);
    }
    return 0;
}

csilk_json_t*
scheduler_repo_list_enabled_by_trigger(csilk_db_pool_t* pool, const char* trigger_type)
{
    if (!pool || !trigger_type || !trigger_type[0]) {
        return NULL;
    }
    const char* sql = "SELECT id, user_id, trigger_config, next_run_at FROM scheduled_jobs "
                      "WHERE trigger_type = ? AND enabled = 1";
    return csilk_db_query_param_json(pool, sql, (const char*[]){trigger_type, NULL});
}
