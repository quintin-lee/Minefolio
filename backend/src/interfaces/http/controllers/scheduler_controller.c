#include "interfaces/http/controllers/scheduler_controller.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "application/scheduler/dtos.h"
#include "application/scheduler/usecases.h"
#include "application/auth/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"

#include "scheduler_controller_internal.h"

void
api_scheduler_jobs_get(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    if (!id_str || !*id_str) {
        respond_bad_request(c, "Missing job id");
        return;
    }
    int64_t job_id = parse_query_int_strict(id_str, -1);
    if (job_id <= 0) {
        respond_bad_request(c, "Invalid job id");
        return;
    }

    bool          is_admin = is_current_user_admin(user_id);
    csilk_json_t* job = NULL;
    int           rc = scheduler_usecase_job_get(db_get_pool(), user_id, is_admin, job_id, &job);
    if (rc != 0 || !job) {
        respond_not_found(c);
        return;
    }
    respond_ok(c, job);
}

void
api_scheduler_jobs_update(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    if (!id_str || !*id_str) {
        respond_bad_request(c, "Missing job id");
        return;
    }
    int64_t job_id = parse_query_int_strict(id_str, -1);
    if (job_id <= 0) {
        respond_bad_request(c, "Invalid job id");
        return;
    }

    bool          is_admin = is_current_user_admin(user_id);
    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "Invalid JSON payload");
        return;
    }

    const char* name = csilk_json_get_string(body, "name");
    const char* desc = csilk_json_get_string(body, "description");
    const char* trigger_type = csilk_json_get_string(body, "trigger_type");

    job_update_dto_t dto;
    memset(&dto, 0, sizeof(dto));
    dto.has_name = (csilk_json_get(body, "name") != NULL);
    dto.has_description = (csilk_json_get(body, "description") != NULL);
    dto.has_trigger_type = (csilk_json_get(body, "trigger_type") != NULL);
    dto.has_trigger_config = (csilk_json_get(body, "trigger_config") != NULL);
    dto.has_payload_config = (csilk_json_get(body, "payload_config") != NULL);
    dto.has_delivery_channel = (csilk_json_get(body, "delivery_channel") != NULL);
    dto.has_delivery_config = (csilk_json_get(body, "delivery_config") != NULL);
    if (name) {
        snprintf(dto.name, sizeof(dto.name), "%s", name);
    }
    if (desc) {
        snprintf(dto.description, sizeof(dto.description), "%s", desc);
    }
    if (trigger_type) {
        snprintf(dto.trigger_type, sizeof(dto.trigger_type), "%s", trigger_type);
    }

    csilk_json_t* tcfg = csilk_json_get(body, "trigger_config");
    if (tcfg) {
        if (csilk_json_is_string(tcfg)) {
            snprintf(dto.trigger_config,
                     sizeof(dto.trigger_config),
                     "%s",
                     csilk_json_string_value(tcfg));
        } else {
            size_t slen = 0;
            char*  s = csilk_json_serialize(tcfg, &slen);
            if (s) {
                snprintf(dto.trigger_config, sizeof(dto.trigger_config), "%s", s);
                free(s);
            }
        }
    }

    csilk_json_t* pcfg = csilk_json_get(body, "payload_config");
    if (pcfg) {
        if (csilk_json_is_string(pcfg)) {
            snprintf(dto.payload_config,
                     sizeof(dto.payload_config),
                     "%s",
                     csilk_json_string_value(pcfg));
        } else {
            size_t slen = 0;
            char*  s = csilk_json_serialize(pcfg, &slen);
            if (s) {
                snprintf(dto.payload_config, sizeof(dto.payload_config), "%s", s);
                free(s);
            }
        }
    }

    const char* dc = csilk_json_get_string(body, "delivery_channel");
    if (dc) {
        snprintf(dto.delivery_channel, sizeof(dto.delivery_channel), "%s", dc);
    }

    csilk_json_t* dcfg = csilk_json_get(body, "delivery_config");
    if (dcfg) {
        if (csilk_json_is_string(dcfg)) {
            snprintf(dto.delivery_config,
                     sizeof(dto.delivery_config),
                     "%s",
                     csilk_json_string_value(dcfg));
        } else {
            size_t slen = 0;
            char*  s = csilk_json_serialize(dcfg, &slen);
            if (s) {
                snprintf(dto.delivery_config, sizeof(dto.delivery_config), "%s", s);
                free(s);
            }
        }
    }

    csilk_json_free(body);

    int rc = scheduler_usecase_job_update(db_get_pool(), user_id, is_admin, job_id, &dto);
    if (rc == 1004) {
        respond_error(c, 1004, "系统内置任务或他人任务仅管理员可编辑");
        return;
    }
    if (rc == 1002) {
        respond_error(c, 1002, "Invalid scheduler job parameters");
        return;
    }
    if (rc != 0) {
        respond_error(c, 500, "Failed to update scheduled job");
        return;
    }

    csilk_json_t* ret = csilk_json_object();
    csilk_json_add_number(ret, "id", (double)job_id);
    respond_ok(c, ret);
}

void
api_scheduler_jobs_delete(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    if (!id_str || !*id_str) {
        respond_bad_request(c, "Missing job id");
        return;
    }
    int64_t job_id = parse_query_int_strict(id_str, -1);
    if (job_id <= 0) {
        respond_bad_request(c, "Invalid job id");
        return;
    }

    int rc = scheduler_usecase_job_delete(db_get_pool(), user_id, job_id);
    if (rc == 1004) {
        respond_error(c, 1004, "系统内置任务不可删除，如不需要可将其停用");
        return;
    }
    if (rc != 0) {
        respond_error(c, 500, "Failed to delete scheduled job");
        return;
    }

    csilk_json_t* ret = csilk_json_object();
    csilk_json_add_number(ret, "id", (double)job_id);
    respond_ok(c, ret);
}

void
api_scheduler_jobs_toggle(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    if (!id_str || !*id_str) {
        respond_bad_request(c, "Missing job id");
        return;
    }
    int64_t job_id = parse_query_int_strict(id_str, -1);
    if (job_id <= 0) {
        respond_bad_request(c, "Invalid job id");
        return;
    }

    bool          is_admin = is_current_user_admin(user_id);
    csilk_json_t* body = mf_bind_json(c);
    bool          enabled = true;
    if (body) {
        if (csilk_json_get(body, "enabled")) {
            enabled = csilk_json_get_bool(body, "enabled");
        }
        csilk_json_free(body);
    }

    int rc = scheduler_usecase_job_toggle(db_get_pool(), user_id, is_admin, job_id, enabled);
    if (rc == 1004) {
        respond_error(c, 1004, "系统内置任务仅管理员可启停，请使用管理员账号操作");
        return;
    }
    if (rc != 0) {
        respond_error(c, 500, "Failed to toggle job");
        return;
    }

    csilk_json_t* ret = csilk_json_object();
    csilk_json_add_number(ret, "id", (double)job_id);
    csilk_json_add_bool(ret, "enabled", enabled);
    respond_ok(c, ret);
}

void
api_scheduler_jobs_run(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    if (!id_str || !*id_str) {
        respond_bad_request(c, "Missing job id");
        return;
    }
    int64_t job_id = parse_query_int_strict(id_str, -1);
    if (job_id <= 0) {
        respond_bad_request(c, "Invalid job id");
        return;
    }

    bool is_admin = is_current_user_admin(user_id);
    int  rc = scheduler_usecase_job_run_now(db_get_pool(), user_id, is_admin, job_id);
    if (rc == 1004) {
        respond_error(c, 1004, "系统内置任务仅管理员可手动执行，请使用管理员账号操作");
        return;
    }
    if (rc != 0) {
        respond_error(c, 500, "Failed to schedule job run");
        return;
    }

    csilk_json_t* ret = csilk_json_object();
    csilk_json_add_string(ret, "message", "Job execution scheduled successfully");
    respond_ok(c, ret);
}

void
api_scheduler_jobs_logs(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    const char* id_str = csilk_ctx_get_param(c, "id");
    int64_t     job_id = id_str ? parse_query_int_strict(id_str, 0) : 0;

    bool is_admin = is_current_user_admin(user_id);

    int64_t     page = 1;
    int64_t     page_size = 20;
    const char* p_str = csilk_ctx_get_query(c, "page");
    if (p_str && *p_str) {
        page = parse_query_int_strict(p_str, 1);
    }
    const char* ps_str = csilk_ctx_get_query(c, "page_size");
    if (ps_str && *ps_str) {
        page_size = parse_query_int_strict(ps_str, 20);
    }

    csilk_json_t* resp = NULL;
    int           rc = scheduler_usecase_job_logs(
        db_get_pool(), user_id, is_admin, job_id, page, page_size, &resp);
    if (rc == 1004) {
        respond_error(c, 1004, "无权查看该任务的执行日志");
        return;
    }
    if (rc != 0 || !resp) {
        respond_error(c, 500, "Failed to fetch job logs");
        return;
    }
    respond_ok(c, resp);
}

void
register_scheduler_routes(csilk_app_t* app)
{
    mf_scheduler_channel_test_init(app);
    csilk_app_get_ext(app,
                      "/api/scheduler/dashboard",
                      api_scheduler_dashboard,
                      NULL,
                      NULL,
                      "Scheduler Dashboard",
                      "");
    csilk_app_get_ext(
        app, "/api/scheduler/jobs", api_scheduler_jobs_list, NULL, NULL, "List Scheduled Jobs", "");
    csilk_app_post_ext(app,
                       "/api/scheduler/jobs",
                       api_scheduler_jobs_create,
                       NULL,
                       NULL,
                       "Create Scheduled Job",
                       "");
    csilk_app_get_ext(app,
                      "/api/scheduler/jobs/:id",
                      api_scheduler_jobs_get,
                      NULL,
                      NULL,
                      "Get Scheduled Job",
                      "");
    csilk_app_put_ext(app,
                      "/api/scheduler/jobs/:id",
                      api_scheduler_jobs_update,
                      NULL,
                      NULL,
                      "Update Scheduled Job",
                      "");
    csilk_app_delete_ext(app,
                         "/api/scheduler/jobs/:id",
                         api_scheduler_jobs_delete,
                         NULL,
                         NULL,
                         "Delete Scheduled Job",
                         "");
    csilk_app_post_ext(app,
                       "/api/scheduler/jobs/:id/toggle",
                       api_scheduler_jobs_toggle,
                       NULL,
                       NULL,
                       "Toggle Job",
                       "");
    csilk_app_post_ext(app,
                       "/api/scheduler/jobs/:id/run",
                       api_scheduler_jobs_run,
                       NULL,
                       NULL,
                       "Run Job Immediately",
                       "");
    csilk_app_get_ext(app,
                      "/api/scheduler/jobs/:id/logs",
                      api_scheduler_jobs_logs,
                      NULL,
                      NULL,
                      "List Job Logs",
                      "");
    csilk_app_get_ext(app,
                      "/api/scheduler/channel",
                      api_scheduler_channel_get,
                      NULL,
                      NULL,
                      "Get Notification Channel",
                      "");
    csilk_app_put_ext(app,
                      "/api/scheduler/channel",
                      api_scheduler_channel_save,
                      NULL,
                      NULL,
                      "Save Notification Channel",
                      "");
    csilk_app_post_ext(app,
                       "/api/scheduler/channel/test",
                       api_scheduler_channel_test,
                       NULL,
                       NULL,
                       "Test Channel",
                       "");
}
