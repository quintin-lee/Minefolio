#include "application/notification/usecases.h"
#include "common/db.h"
#include "domain/notification/entity.h"
#include "domain/notification/repository.h"
#include "domain/notification/rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
build_entity_from_cmd(const notification_emit_cmd_t* cmd,
                      mf_notification_t*             out_entity,
                      char*                          content_buf,
                      size_t                         content_cap)
{
    if (!cmd || !out_entity || cmd->user_id <= 0 || !cmd->title || !cmd->title[0]) {
        return -1;
    }
    memset(out_entity, 0, sizeof(*out_entity));
    out_entity->user_id = cmd->user_id;
    out_entity->ledger_id = cmd->ledger_id > 0 ? cmd->ledger_id : 0;

    const char* cat = (cmd->category && mf_notification_rule_valid_category(cmd->category))
                          ? cmd->category
                          : "system";
    const char* sev = (cmd->severity && mf_notification_rule_valid_severity(cmd->severity))
                          ? cmd->severity
                          : "info";
    snprintf(out_entity->category, sizeof(out_entity->category), "%s", cat);
    snprintf(out_entity->severity, sizeof(out_entity->severity), "%s", sev);

    mf_notification_rule_sanitize_text(
        cmd->title, out_entity->title, sizeof(out_entity->title), 200);
    if (!out_entity->title[0]) {
        return -1;
    }

    if (content_buf && content_cap > 0) {
        mf_notification_rule_sanitize_text(
            cmd->content, content_buf, content_cap, MF_NOTIFICATION_CONTENT_CAP - 1);
        out_entity->content = content_buf;
    } else {
        out_entity->content = "";
    }

    if (cmd->action_url && mf_notification_rule_valid_action_url(cmd->action_url)) {
        snprintf(out_entity->action_url, sizeof(out_entity->action_url), "%s", cmd->action_url);
    }
    if (cmd->dedup_key && cmd->dedup_key[0]) {
        mf_notification_rule_sanitize_text(
            cmd->dedup_key, out_entity->dedup_key, sizeof(out_entity->dedup_key), 120);
    }
    return 0;
}

int
notification_usecase_emit(void* pool, const notification_emit_cmd_t* cmd, int64_t* out_id)
{
    if (!pool || !cmd) {
        CSILK_LOG_W("notification_usecase_emit: missing pool or cmd");
        return -1;
    }
    char* content_buf = (char*)malloc(MF_NOTIFICATION_CONTENT_CAP);
    if (!content_buf) {
        CSILK_LOG_W("notification_usecase_emit: failed to allocate content buffer (user_id=%lld)",
                    (long long)cmd->user_id);
        return -1;
    }
    mf_notification_t entity;
    if (build_entity_from_cmd(cmd, &entity, content_buf, MF_NOTIFICATION_CONTENT_CAP) != 0) {
        CSILK_LOG_W("notification_usecase_emit: invalid command (user_id=%lld, category=%s)",
                    (long long)cmd->user_id,
                    cmd->category ? cmd->category : "");
        free(content_buf);
        return -1;
    }
    int rc = mf_notification_repo_create(pool, &entity, out_id);
    if (rc < 0) {
        CSILK_LOG_W("notification_usecase_emit: repo create failed "
                    "(user_id=%lld, ledger_id=%lld, category=%s, dedup_key=%s)",
                    (long long)entity.user_id,
                    (long long)entity.ledger_id,
                    entity.category,
                    entity.dedup_key);
    }
    free(content_buf);
    return rc;
}

int
notification_usecase_emit_admins(void* pool, const notification_emit_cmd_t* cmd)
{
    if (!pool || !cmd || !cmd->title || !cmd->title[0]) {
        return -1;
    }
    csilk_json_t* admins = (csilk_json_t*)mf_notification_repo_list_admin_ids(pool);
    if (!admins) {
        return -1;
    }
    size_t n = csilk_json_array_size(admins);
    int    sent = 0;
    for (size_t i = 0; i < n; i++) {
        int64_t uid = db_get_int(csilk_json_array_get(admins, i), "id");
        if (uid <= 0) {
            continue;
        }
        notification_emit_cmd_t item = *cmd;
        item.user_id = uid;
        if (notification_usecase_emit(pool, &item, NULL) >= 0) {
            sent++;
        }
    }
    csilk_json_free(admins);
    return sent > 0 ? 0 : -1;
}

int
notification_usecase_list(void*          pool,
                          int64_t        user_id,
                          int64_t        ledger_id,
                          const char*    category,
                          bool           unread_only,
                          int64_t        page,
                          int64_t        page_size,
                          csilk_json_t** out_resp)
{
    if (!pool || user_id <= 0 || !out_resp) {
        return -1;
    }
    if (page < 1) {
        page = 1;
    }
    if (page_size < 1) {
        page_size = 20;
    }
    if (page_size > 100) {
        page_size = 100;
    }
    const char* eff_cat =
        (category && category[0] && mf_notification_rule_valid_category(category)) ? category : NULL;

    int64_t       total = 0;
    csilk_json_t* list = (csilk_json_t*)mf_notification_repo_list_paged(
        pool, user_id, ledger_id, eff_cat, unread_only, page, page_size, &total);
    int64_t unread_count = mf_notification_repo_unread_count(pool, user_id, ledger_id);

    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_array(resp, "list", list ? list : csilk_json_array());
    csilk_json_add_number(resp, "total", (double)total);
    csilk_json_add_number(resp, "page", (double)page);
    csilk_json_add_number(resp, "page_size", (double)page_size);
    csilk_json_add_number(resp, "unread_count", (double)unread_count);
    *out_resp = resp;
    return 0;
}

int64_t
notification_usecase_unread_count(void* pool, int64_t user_id, int64_t ledger_id)
{
    return mf_notification_repo_unread_count(pool, user_id, ledger_id);
}

int
notification_usecase_mark_read(void* pool, int64_t user_id, int64_t id)
{
    return mf_notification_repo_mark_read(pool, user_id, id);
}

int
notification_usecase_mark_all_read(
    void* pool, int64_t user_id, int64_t ledger_id, const char* category, int64_t* out_affected)
{
    const char* eff_cat =
        (category && category[0] && mf_notification_rule_valid_category(category)) ? category : NULL;
    return mf_notification_repo_mark_all_read(pool, user_id, ledger_id, eff_cat, out_affected);
}

int
notification_usecase_delete(void* pool, int64_t user_id, int64_t id)
{
    return mf_notification_repo_delete(pool, user_id, id);
}

int
notification_usecase_clear_read(
    void* pool, int64_t user_id, int64_t ledger_id, const char* category, int64_t* out_affected)
{
    const char* eff_cat =
        (category && category[0] && mf_notification_rule_valid_category(category)) ? category : NULL;
    return mf_notification_repo_delete_read(pool, user_id, ledger_id, eff_cat, out_affected);
}

int
notification_usecase_purge_expired(void* pool, int read_days, int unread_days)
{
    return mf_notification_repo_purge_expired(pool, read_days, unread_days);
}
