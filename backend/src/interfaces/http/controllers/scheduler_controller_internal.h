#pragma once

static bool
is_current_user_admin(int64_t user_id)
{
    return auth_usecase_is_instance_admin(db_get_pool(), user_id) != 0;
}

void
api_scheduler_dashboard(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    bool          is_admin = is_current_user_admin(user_id);
    csilk_json_t* resp = NULL;
    int           rc = scheduler_usecase_dashboard(db_get_pool(), user_id, is_admin, &resp);
    if (rc != 0 || !resp) {
        respond_error(c, 500, "Failed to load scheduler dashboard");
        return;
    }
    respond_ok(c, resp);
}

void
api_scheduler_jobs_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    bool is_admin = is_current_user_admin(user_id);

    int64_t page = 1;
    int64_t page_size = 20;
    parse_page_params(c, &page, &page_size);

    csilk_json_t* resp = NULL;
    int rc = scheduler_usecase_job_list(db_get_pool(), user_id, is_admin, page, page_size, &resp);
    if (rc != 0 || !resp) {
        respond_error(c, 500, "Failed to list scheduled jobs");
        return;
    }
    respond_ok(c, resp);
}

void
api_scheduler_jobs_create(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    csilk_json_t* body = mf_bind_json(c);
    if (!body) {
        respond_bad_request(c, "Invalid JSON payload");
        return;
    }

    const char* name = csilk_json_get_string(body, "name");
    const char* desc = csilk_json_get_string(body, "description");
    const char* job_type = csilk_json_get_string(body, "job_type");
    const char* trigger_type = csilk_json_get_string(body, "trigger_type");

    if (!name || !*name || !job_type || !*job_type || !trigger_type || !*trigger_type) {
        csilk_json_free(body);
        respond_bad_request(c, "Missing required fields: name, job_type, trigger_type");
        return;
    }

    job_create_dto_t dto;
    memset(&dto, 0, sizeof(dto));
    snprintf(dto.name, sizeof(dto.name), "%s", name);
    if (desc) {
        snprintf(dto.description, sizeof(dto.description), "%s", desc);
    }
    snprintf(dto.job_type, sizeof(dto.job_type), "%s", job_type);
    snprintf(dto.trigger_type, sizeof(dto.trigger_type), "%s", trigger_type);

    /* Serialized or string configs */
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
    } else {
        snprintf(dto.delivery_channel, sizeof(dto.delivery_channel), "user_default");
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

    bool          is_admin = is_current_user_admin(user_id);
    csilk_json_t* new_job = NULL;
    int rc = scheduler_usecase_job_create(db_get_pool(), user_id, is_admin, &dto, &new_job);
    if (rc == 1004) {
        respond_error(c, 1004, "Forbidden: admin privileges required for system_builtin jobs");
        return;
    }
    if (rc == 1002) {
        bool valid_job_type = (strcmp(dto.job_type, "ai_prompt") == 0 ||
                               strcmp(dto.job_type, "structured_report") == 0 ||
                               strcmp(dto.job_type, "system_builtin") == 0);
        respond_bad_request(c,
                            valid_job_type
                                ? "Invalid trigger_config or cron expression"
                                : "Invalid job_type");
        return;
    }
    if (rc != 0 || !new_job) {
        respond_error(c, 500, "Failed to create scheduled job");
        return;
    }
    respond_ok(c, new_job);
}
