/**
 * @file notification_controller.c
 * @brief 站内消息中心 HTTP 控制器
 *
 * GET    /api/notifications
 * GET    /api/notifications/unread-count
 * POST   /api/notifications/read-all
 * POST   /api/notifications/:id/read
 * DELETE /api/notifications/read
 * DELETE /api/notifications/:id
 */
#include "interfaces/http/controllers/notification_controller.h"
#include "application/notification/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "common/response.h"
#include "domain/notification/rules.h"
#include <string.h>

static bool
parse_optional_ledger_scope(csilk_ctx_t*     c,
                            csilk_db_pool_t* pool,
                            int64_t          user_id,
                            int64_t          body_ledger_id,
                            int64_t*         out_ledger_id)
{
    *out_ledger_id = 0;
    int64_t     lid = 0;
    const char* lid_query = csilk_get_query(c, "ledger_id");
    const char* lid_header = csilk_get_header(c, "X-Ledger-Id");
    if (body_ledger_id > 0) {
        lid = body_ledger_id;
    } else if (lid_query && lid_query[0]) {
        lid = parse_query_int_strict(lid_query, -1);
        if (lid < 0) {
            respond_bad_request(c, "Invalid ledger_id");
            return false;
        }
    } else if (lid_header && lid_header[0]) {
        lid = parse_query_int_strict(lid_header, -1);
        if (lid < 0) {
            respond_bad_request(c, "Invalid X-Ledger-Id");
            return false;
        }
    }
    if (lid > 0) {
        char role[32] = {0};
        if (!ledger_get_user_role(pool, lid, user_id, role, sizeof(role))) {
            respond_error(c, 1004, "Forbidden: you are not a member of this ledger");
            return false;
        }
    }
    *out_ledger_id = lid;
    return true;
}

static void
api_notifications_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_db_pool_t* pool = db_get_pool();

    int64_t ledger_id = 0;
    if (!parse_optional_ledger_scope(c, pool, user_id, 0, &ledger_id)) {
        return;
    }

    int64_t page = 1, page_size = 20;
    parse_page_params(c, &page, &page_size);
    if (page_size > 100) {
        page_size = 100;
    }

    const char* category = csilk_get_query(c, "category");
    if (category && category[0] && !mf_notification_rule_valid_category(category)) {
        respond_bad_request(c, "Invalid notification category");
        return;
    }

    const char* unread_str = csilk_get_query(c, "unread_only");
    bool        unread_only =
        (unread_str && (strcmp(unread_str, "1") == 0 || strcmp(unread_str, "true") == 0));

    csilk_json_t* resp = NULL;
    if (notification_usecase_list(
            pool, user_id, ledger_id, category, unread_only, page, page_size, &resp) != 0 ||
        !resp) {
        respond_error(c, 500, "Failed to list notifications");
        return;
    }
    respond_ok(c, resp);
}

static void
api_notifications_unread_count(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_db_pool_t* pool = db_get_pool();
    int64_t          ledger_id = 0;
    if (!parse_optional_ledger_scope(c, pool, user_id, 0, &ledger_id)) {
        return;
    }
    int64_t       cnt = notification_usecase_unread_count(pool, user_id, ledger_id);
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "unread_count", (double)cnt);
    respond_ok(c, resp);
}

static void
api_notifications_mark_read(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    const char* id_str = csilk_get_param(c, "id");
    int64_t     id = (id_str && id_str[0]) ? parse_query_int_strict(id_str, -1) : -1;
    if (id <= 0) {
        respond_bad_request(c, "Invalid notification id");
        return;
    }
    int rc = notification_usecase_mark_read(db_get_pool(), user_id, id);
    if (rc == 1) {
        respond_not_found(c);
        return;
    }
    if (rc != 0) {
        respond_error(c, 500, "Failed to mark notification read");
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_int(resp, "id", id);
    csilk_json_add_int(resp, "is_read", 1);
    respond_ok(c, resp);
}

static void
api_notifications_mark_all_read(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_db_pool_t* pool = db_get_pool();

    char          cat_buf[32] = {0};
    int64_t       body_lid = 0;
    csilk_json_t* body = csilk_bind_json(c);
    if (body) {
        const char* bc = csilk_json_get_string(body, "category");
        if (bc && bc[0]) {
            snprintf(cat_buf, sizeof(cat_buf), "%s", bc);
        }
        if (csilk_json_get(body, "ledger_id")) {
            body_lid = db_get_int(body, "ledger_id");
        }
        csilk_json_free(body);
    }

    const char* qcat = csilk_get_query(c, "category");
    if (!cat_buf[0] && qcat && qcat[0]) {
        snprintf(cat_buf, sizeof(cat_buf), "%s", qcat);
    }
    if (cat_buf[0] && !mf_notification_rule_valid_category(cat_buf)) {
        respond_bad_request(c, "Invalid notification category");
        return;
    }

    int64_t ledger_id = 0;
    if (!parse_optional_ledger_scope(c, pool, user_id, body_lid, &ledger_id)) {
        return;
    }

    int64_t updated = 0;
    if (notification_usecase_mark_all_read(pool, user_id, ledger_id, cat_buf, &updated) != 0) {
        respond_error(c, 500, "Failed to mark notifications read");
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "updated", (double)updated);
    respond_ok(c, resp);
}

static void
api_notifications_delete(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    const char* id_str = csilk_get_param(c, "id");
    int64_t     id = (id_str && id_str[0]) ? parse_query_int_strict(id_str, -1) : -1;
    if (id <= 0) {
        respond_bad_request(c, "Invalid notification id");
        return;
    }
    int rc = notification_usecase_delete(db_get_pool(), user_id, id);
    if (rc == 1) {
        respond_not_found(c);
        return;
    }
    if (rc != 0) {
        respond_error(c, 500, "Failed to delete notification");
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_bool(resp, "deleted", 1);
    csilk_json_add_int(resp, "id", id);
    respond_ok(c, resp);
}

static void
api_notifications_clear_read(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }
    csilk_db_pool_t* pool = db_get_pool();

    const char* category = csilk_get_query(c, "category");
    if (category && category[0] && !mf_notification_rule_valid_category(category)) {
        respond_bad_request(c, "Invalid notification category");
        return;
    }

    int64_t ledger_id = 0;
    if (!parse_optional_ledger_scope(c, pool, user_id, 0, &ledger_id)) {
        return;
    }

    int64_t deleted = 0;
    if (notification_usecase_clear_read(pool, user_id, ledger_id, category, &deleted) != 0) {
        respond_error(c, 500, "Failed to clear read notifications");
        return;
    }
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_number(resp, "deleted", (double)deleted);
    respond_ok(c, resp);
}

void
register_notification_routes(csilk_app_t* app)
{
    if (!app) {
        return;
    }
    csilk_app_get(app, "/api/notifications", api_notifications_list);
    csilk_app_get(app, "/api/notifications/unread-count", api_notifications_unread_count);
    csilk_app_post(app, "/api/notifications/read-all", api_notifications_mark_all_read);
    csilk_app_post(app, "/api/notifications/:id/read", api_notifications_mark_read);
    csilk_app_delete(app, "/api/notifications/read", api_notifications_clear_read);
    csilk_app_delete(app, "/api/notifications/:id", api_notifications_delete);
}
