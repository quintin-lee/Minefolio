#include "infrastructure/repositories/scheduler_repo_impl.h"
#include "common/db.h"
#include "common/sql_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "scheduler_repo_impl_internal.h"

static const char* const k_job_int_keys[] = {
    "id", "user_id", "enabled", "is_builtin", "last_run_duration_ms"};
static const char* const k_job_str_keys[] = {"name",
                                             "description",
                                             "job_type",
                                             "trigger_type",
                                             "trigger_config",
                                             "payload_config",
                                             "delivery_channel",
                                             "delivery_config",
                                             "last_run_at",
                                             "last_run_status",
                                             "next_run_at",
                                             "created_at",
                                             "updated_at"};

csilk_json_t*
mf_scheduler_repo_job_list(csilk_db_pool_t* pool,
                           int64_t          user_id,
                           bool             is_admin,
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

    const char* count_sql =
        is_admin
            ? "SELECT COUNT(*) as total FROM scheduled_jobs"
            : "SELECT COUNT(*) as total FROM scheduled_jobs WHERE (user_id = ? OR is_builtin = 1)";

    const char* list_sql =
        is_admin ? "SELECT * FROM scheduled_jobs "
                   "ORDER BY is_builtin DESC, id ASC LIMIT ? OFFSET ?"
                 : "SELECT * FROM scheduled_jobs WHERE (user_id = ? OR is_builtin = 1) "
                   "ORDER BY is_builtin DESC, id ASC LIMIT ? OFFSET ?";

    if (out_total) {
        *out_total = 0;
        csilk_json_t* cres =
            is_admin
                ? csilk_db_query_json(db_pool, count_sql)
                : csilk_db_query_param_json_typed(
                      db_pool,
                      count_sql,
                      (const csilk_db_param_t[]){db_param_i64(user_id), csilk_db_params_end()});
        if (cres) {
            if (csilk_json_array_size(cres) > 0) {
                csilk_json_t* crow = csilk_json_array_get(cres, 0);
                *out_total = db_get_int(crow, "total");
            }
            csilk_json_free(cres);
        }
    }

    csilk_json_t* raw =
        is_admin
            ? csilk_db_query_param_json_typed(db_pool,
                                              list_sql,
                                              (const csilk_db_param_t[]){db_param_i64(page_size),
                                                                         db_param_i64(offset),
                                                                         csilk_db_params_end()})
            : csilk_db_query_param_json_typed(db_pool,
                                              list_sql,
                                              (const csilk_db_param_t[]){db_param_i64(user_id),
                                                                         db_param_i64(page_size),
                                                                         db_param_i64(offset),
                                                                         csilk_db_params_end()});
    return mf_scheduler_normalize_row_array(raw,
                                            k_job_int_keys,
                                            sizeof(k_job_int_keys) / sizeof(k_job_int_keys[0]),
                                            k_job_str_keys,
                                            sizeof(k_job_str_keys) / sizeof(k_job_str_keys[0]));
}

csilk_json_t*
mf_scheduler_repo_job_get(csilk_db_pool_t* pool, int64_t user_id, bool is_admin, int64_t job_id)
{
    if (!pool || job_id <= 0) {
        return NULL;
    }
    csilk_db_pool_t* db_pool = pool;

    const char* sql = is_admin ? "SELECT * FROM scheduled_jobs WHERE id = ? LIMIT 1"
                               : "SELECT * FROM scheduled_jobs WHERE id = ? AND (user_id = ? OR "
                                 "is_builtin = 1) LIMIT 1";

    csilk_json_t* res =
        is_admin
            ? csilk_db_query_param_json_typed(
                  db_pool,
                  sql,
                  (const csilk_db_param_t[]){db_param_i64(job_id), csilk_db_params_end()})
            : csilk_db_query_param_json_typed(db_pool,
                                              sql,
                                              (const csilk_db_param_t[]){db_param_i64(job_id),
                                                                         db_param_i64(user_id),
                                                                         csilk_db_params_end()});
    if (!res) {
        return NULL;
    }

    if (csilk_json_array_size(res) == 0) {
        csilk_json_free(res);
        return NULL;
    }

    csilk_json_t* row = csilk_json_array_get(res, 0);
    csilk_json_t* item =
        mf_scheduler_normalize_row(row,
                                   k_job_int_keys,
                                   sizeof(k_job_int_keys) / sizeof(k_job_int_keys[0]),
                                   k_job_str_keys,
                                   sizeof(k_job_str_keys) / sizeof(k_job_str_keys[0]));
    csilk_json_free(res);
    return item;
}

int64_t
mf_scheduler_repo_job_create(csilk_db_pool_t* pool,
                             int64_t          user_id,
                             const char*      name,
                             const char*      desc,
                             const char*      job_type,
                             const char*      trigger_type,
                             const char*      trigger_cfg,
                             const char*      payload_cfg,
                             const char*      delivery_channel,
                             const char*      delivery_cfg,
                             const char*      next_run_at)
{
    if (!pool || !name || !job_type || !trigger_type) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    const char* sql =
        "INSERT INTO scheduled_jobs (user_id, name, description, job_type, trigger_type, "
        "trigger_config, payload_config, delivery_channel, delivery_config, enabled, is_builtin, "
        "next_run_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 1, 0, ?) RETURNING id";

    csilk_json_t* res = csilk_db_query_param_json(
        db_pool,
        sql,
        (const char*[]){uid_str,
                        name,
                        desc ? desc : "",
                        job_type,
                        trigger_type,
                        trigger_cfg ? trigger_cfg : "{}",
                        payload_cfg ? payload_cfg : "{}",
                        delivery_channel ? delivery_channel : "user_default",
                        delivery_cfg ? delivery_cfg : "{}",
                        next_run_at ? next_run_at : "",
                        NULL});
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
mf_scheduler_repo_job_update(csilk_db_pool_t* pool,
                             int64_t          user_id,
                             bool             is_admin,
                             int64_t          job_id,
                             const char*      name,
                             const char*      desc,
                             const char*      trigger_type,
                             const char*      trigger_cfg,
                             const char*      payload_cfg,
                             const char*      delivery_channel,
                             const char*      delivery_cfg,
                             const char*      next_run_at)
{
    if (!pool || job_id <= 0 || !name || !trigger_type) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    char jid_str[32], uid_str[32];
    snprintf(jid_str, sizeof(jid_str), "%lld", (long long)job_id);
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    const char* sql = is_admin ? "UPDATE scheduled_jobs SET name = ?, description = ?, "
                                 "trigger_type = ?, trigger_config = ?, "
                                 "payload_config = ?, delivery_channel = ?, delivery_config = ?, "
                                 "next_run_at = ?, updated_at = CURRENT_TIMESTAMP "
                                 "WHERE id = ? AND (user_id = ? OR user_id = 0 OR is_builtin = 1)"
                               : "UPDATE scheduled_jobs SET name = ?, description = ?, "
                                 "trigger_type = ?, trigger_config = ?, "
                                 "payload_config = ?, delivery_channel = ?, delivery_config = ?, "
                                 "next_run_at = ?, updated_at = CURRENT_TIMESTAMP "
                                 "WHERE id = ? AND user_id = ? AND is_builtin = 0 AND user_id != 0";

    return csilk_db_exec_param(db_pool,
                               sql,
                               (const char*[]){name,
                                               desc ? desc : "",
                                               trigger_type,
                                               trigger_cfg ? trigger_cfg : "{}",
                                               payload_cfg ? payload_cfg : "{}",
                                               delivery_channel ? delivery_channel : "user_default",
                                               delivery_cfg ? delivery_cfg : "{}",
                                               next_run_at ? next_run_at : "",
                                               jid_str,
                                               uid_str,
                                               NULL});
}

int
mf_scheduler_repo_job_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t job_id)
{
    if (!pool || job_id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    const char* sql = "DELETE FROM scheduled_jobs WHERE id = ? AND user_id = ? AND is_builtin = 0 "
                      "AND user_id != 0";
    return csilk_db_exec_param_typed(db_pool,
                                     sql,
                                     (const csilk_db_param_t[]){db_param_i64(job_id),
                                                                db_param_i64(user_id),
                                                                csilk_db_params_end()});
}

int
mf_scheduler_repo_job_set_enabled(
    csilk_db_pool_t* pool, int64_t user_id, bool is_admin, int64_t job_id, bool enabled)
{
    if (!pool || job_id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    if (is_admin) {
        const char* sql =
            "UPDATE scheduled_jobs SET enabled = ?, updated_at = CURRENT_TIMESTAMP WHERE id = ?";
        return csilk_db_exec_param_typed(db_pool,
                                         sql,
                                         (const csilk_db_param_t[]){db_param_i64(enabled ? 1 : 0),
                                                                    db_param_i64(job_id),
                                                                    csilk_db_params_end()});
    }

    const char* sql = "UPDATE scheduled_jobs SET enabled = ?, updated_at = CURRENT_TIMESTAMP "
                      "WHERE id = ? AND user_id = ? AND is_builtin = 0 AND user_id != 0";

    return csilk_db_exec_param_typed(db_pool,
                                     sql,
                                     (const csilk_db_param_t[]){db_param_i64(enabled ? 1 : 0),
                                                                db_param_i64(job_id),
                                                                db_param_i64(user_id),
                                                                csilk_db_params_end()});
}

int
mf_scheduler_repo_job_update_last_run(csilk_db_pool_t* pool,
                                      int64_t          job_id,
                                      const char*      status,
                                      int              duration_ms,
                                      const char*      next_run_at)
{
    if (!pool || job_id <= 0) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    char now_str[64];
    mf_scheduler_repo_get_now_str(now_str, sizeof(now_str));

    if (next_run_at && *next_run_at) {
        const char* sql = "UPDATE scheduled_jobs SET last_run_at = ?, last_run_status = ?, "
                          "last_run_duration_ms = ?, "
                          "next_run_at = ?, updated_at = CURRENT_TIMESTAMP WHERE id = ?";
        return csilk_db_exec_param_typed(
            db_pool,
            sql,
            (const csilk_db_param_t[]){db_param_text(now_str),
                                       db_param_text(status ? status : ""),
                                       db_param_i64(duration_ms),
                                       db_param_text(next_run_at),
                                       db_param_i64(job_id),
                                       csilk_db_params_end()});
    }

    const char* sql =
        "UPDATE scheduled_jobs SET last_run_at = ?, last_run_status = ?, last_run_duration_ms = ?, "
        "updated_at = CURRENT_TIMESTAMP WHERE id = ?";

    return csilk_db_exec_param_typed(db_pool,
                                     sql,
                                     (const csilk_db_param_t[]){db_param_text(now_str),
                                                                db_param_text(status ? status : ""),
                                                                db_param_i64(duration_ms),
                                                                db_param_i64(job_id),
                                                                csilk_db_params_end()});
}

int
mf_scheduler_repo_job_init_next_run(csilk_db_pool_t* pool, int64_t job_id, const char* next_run_at)
{
    if (!pool || job_id <= 0 || !next_run_at || !*next_run_at) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    const char* sql = "UPDATE scheduled_jobs SET next_run_at = ?, updated_at = CURRENT_TIMESTAMP "
                      "WHERE id = ? AND (next_run_at IS NULL OR next_run_at = '')";

    return csilk_db_exec_param_typed(db_pool,
                                     sql,
                                     (const csilk_db_param_t[]){db_param_text(next_run_at),
                                                                db_param_i64(job_id),
                                                                csilk_db_params_end()});
}

int64_t
mf_scheduler_repo_job_create_builtin(csilk_db_pool_t* pool,
                                     const char*      name,
                                     const char*      desc,
                                     const char*      job_type,
                                     const char*      trigger_type,
                                     const char*      trigger_cfg,
                                     const char*      payload_cfg,
                                     const char*      delivery_channel,
                                     const char*      delivery_cfg,
                                     const char*      next_run_at)
{
    if (!pool || !name || !job_type || !trigger_type) {
        return -1;
    }
    csilk_db_pool_t* db_pool = pool;

    const char* sql =
        "INSERT INTO scheduled_jobs (user_id, name, description, job_type, trigger_type, "
        "trigger_config, payload_config, delivery_channel, delivery_config, enabled, is_builtin, "
        "next_run_at) "
        "VALUES (0, ?, ?, ?, ?, ?, ?, ?, ?, 1, 1, ?) RETURNING id";

    csilk_json_t* res =
        csilk_db_query_param_json(db_pool,
                                  sql,
                                  (const char*[]){name,
                                                  desc ? desc : "",
                                                  job_type,
                                                  trigger_type,
                                                  trigger_cfg ? trigger_cfg : "{}",
                                                  payload_cfg ? payload_cfg : "{}",
                                                  delivery_channel ? delivery_channel : "silent_db",
                                                  delivery_cfg ? delivery_cfg : "{}",
                                                  next_run_at ? next_run_at : "",
                                                  NULL});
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

csilk_json_t*
mf_scheduler_repo_job_get_by_name(csilk_db_pool_t* pool, const char* name)
{
    if (!pool || !name || !*name) {
        return NULL;
    }
    csilk_db_pool_t* db_pool = pool;

    const char*   sql = "SELECT * FROM scheduled_jobs WHERE name = ? LIMIT 1";
    csilk_json_t* res = csilk_db_query_param_json(db_pool, sql, (const char*[]){name, NULL});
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

bool
mf_scheduler_repo_is_builtin_enabled(csilk_db_pool_t* pool, const char* handler_name)
{
    if (!pool || !handler_name || !*handler_name) {
        return true;
    }
    csilk_db_pool_t* db_pool = pool;

    char like_pattern[128];
    snprintf(like_pattern, sizeof(like_pattern), "%%\"handler\":\"%s\"%%", handler_name);

    const char* sql =
        "SELECT enabled FROM scheduled_jobs WHERE is_builtin = 1 AND payload_config LIKE ? LIMIT 1";

    csilk_json_t* res =
        csilk_db_query_param_json(db_pool, sql, (const char*[]){like_pattern, NULL});
    if (!res) {
        return true;
    }

    bool enabled = true;
    if (csilk_json_array_size(res) > 0) {
        csilk_json_t* row = csilk_json_array_get(res, 0);
        enabled = (db_get_int(row, "enabled") == 1);
    }
    csilk_json_free(res);
    return enabled;
}

int
mf_scheduler_repo_job_claim_cron_run(csilk_db_pool_t* pool,
                                     int64_t          job_id,
                                     const char*      expected_next_run,
                                     const char*      new_next_run)
{
    if (!pool || job_id <= 0 || !expected_next_run || !new_next_run) {
        return 0;
    }
    csilk_db_pool_t* db_pool = pool;

    const char* sql =
        "UPDATE scheduled_jobs SET next_run_at = ?, last_run_status = 'running', updated_at = "
        "CURRENT_TIMESTAMP WHERE id = ? AND next_run_at = ? RETURNING id";

    csilk_json_t* res =
        csilk_db_query_param_json_typed(db_pool,
                                        sql,
                                        (const csilk_db_param_t[]){db_param_text(new_next_run),
                                                                   db_param_i64(job_id),
                                                                   db_param_text(expected_next_run),
                                                                   csilk_db_params_end()});
    if (!res) {
        return 0;
    }

    int claimed = (csilk_json_array_size(res) > 0) ? 1 : 0;
    csilk_json_free(res);
    return claimed;
}
