#include "interfaces/http/controllers/im_bot_instance_controller.h"

#include "application/ai/im_bot_instance_usecases.h"
#include "application/ai/im_push_usecases.h"
#include "application/task/async_task_manager.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include "csilk/core/ctx/async.h"
#include "interfaces/http/controllers/im_bot_controller.h"
#include "middlewares/gateway_auth.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "im_bot_instance_controller_internal.h"

static void
api_im_instance_create(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   platform = im_instance_json_string(body, "platform");
    const char*   adapter = im_instance_json_string(body, "adapter");
    if (platform == NULL) {
        platform = "wechat";
    }
    if (adapter == NULL) {
        adapter = "ilink";
    }

    csilk_db_pool_t* pool = db_get_pool();
    csilk_json_t*    out = NULL;
    int              code = 1002;
    char             err[256] = {0};
    int              rc =
        im_instance_usecase_create(pool, user_id, platform, adapter, &out, &code, err, sizeof(err));
    if (body) {
        csilk_json_free(body);
    }
    if (rc != 0) {
        im_instance_respond_error(c, code, err);
        return;
    }
    claim_waiter_wake_matching(out ? db_get_int(out, "id") : 0);
    respond_ok(c, out);
}

static void
api_im_instance_list(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t page = 1;
    int64_t page_size = 20;
    parse_page_params(c, &page, &page_size);

    int64_t       total = 0;
    csilk_json_t* out =
        im_instance_usecase_list_paged(db_get_pool(), user_id, page, page_size, &total);
    respond_page_ok(c, out ? out : csilk_json_array(), total, page, page_size);
}

static void
api_im_instance_get(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* out = im_instance_usecase_get(db_get_pool(), user_id, id);
    if (out == NULL) {
        respond_not_found(c);
        return;
    }
    respond_ok(c, out);
}

static void
api_im_instance_relogin(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    int  code = 1002;
    char err[256] = {0};
    int  rc = im_instance_usecase_relogin(db_get_pool(), user_id, id, &code, err, sizeof(err));
    if (rc == 0) {
        claim_waiter_wake_matching(id);
    }
    (void)im_instance_ok_or_error(c, rc, code, err);
}

static void
api_im_instance_verify_code(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   code_str = im_instance_json_string(body, "code");
    if (code_str == NULL || code_str[0] == '\0') {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "请输入验证码");
        return;
    }
    int  code = 1002;
    char err[256] = {0};
    int  rc = im_instance_usecase_verify_code(
        db_get_pool(), user_id, id, code_str, &code, err, sizeof(err));
    if (body) {
        csilk_json_free(body);
    }
    if (rc == 0) {
        claim_waiter_wake_matching(id);
    }
    (void)im_instance_ok_or_error(c, rc, code, err);
}

static void
api_im_instance_set_enabled(csilk_ctx_t* c, int enabled)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    int  code = 1002;
    char err[256] = {0};
    int  rc = im_instance_usecase_set_enabled(
        db_get_pool(), user_id, id, enabled, &code, err, sizeof(err));
    if (rc == 0) {
        claim_waiter_wake_matching(id);
    }
    (void)im_instance_ok_or_error(c, rc, code, err);
}

static void
api_im_instance_enable(csilk_ctx_t* c)
{
    api_im_instance_set_enabled(c, 1);
}

static void
api_im_instance_disable(csilk_ctx_t* c)
{
    api_im_instance_set_enabled(c, 0);
}

static void
api_im_instance_set_capability(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   capability = im_instance_json_string(body, "capability");
    if (!capability || capability[0] == 0) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "capability 不能为空");
        return;
    }
    char cap_buf[32] = {0};
    strncpy(cap_buf, capability, sizeof(cap_buf) - 1);
    if (body) {
        csilk_json_free(body);
    }
    int  code = 1002;
    char err[256] = {0};
    int  rc = im_instance_usecase_set_capability(
        db_get_pool(), user_id, id, cap_buf, &code, err, sizeof(err));
    if (rc == 0) {
        claim_waiter_wake_matching(id);
    }
    (void)im_instance_ok_or_error(c, rc, code, err);
}

static void
api_im_instance_delete(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    int  code = 1002;
    char err[256] = {0};
    int  rc = im_instance_usecase_delete(db_get_pool(), user_id, id, &code, err, sizeof(err));
    if (rc == 0) {
        claim_waiter_wake_matching(id);
    }
    (void)im_instance_ok_or_error(c, rc, code, err);
}

/* Gateway-facing routes. */

static void
api_gateway_instance_list(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    csilk_json_t* list = im_instance_gateway_list(db_get_pool());
    csilk_json_t* wrap = csilk_json_object();
    csilk_json_add_object(wrap, "instances", list ? list : csilk_json_array());
    respond_ok(c, wrap);
}

static void
api_gateway_instance_get(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* out = im_instance_gateway_get(db_get_pool(), id);
    if (out == NULL) {
        respond_not_found(c);
        return;
    }
    respond_ok(c, out);
}

static void
api_gateway_instance_status(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    int           code = 1002;
    char          err[256] = {0};
    int           rc = im_instance_gateway_status(db_get_pool(), id, body, &code, err, sizeof(err));
    if (body) {
        csilk_json_free(body);
    }
    if (rc == 0) {
        claim_waiter_wake_matching(id);
    }
    (void)im_instance_ok_or_error(c, rc, code, err);
}

static void
api_gateway_instance_heartbeat(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   last_inbound_at = im_instance_json_string(body, "last_inbound_at");
    int           code = 1002;
    char          err[256] = {0};
    csilk_json_t* out = NULL;
    int           rc = im_instance_gateway_heartbeat_ext(
        db_get_pool(), id, last_inbound_at, &out, &code, err, sizeof(err));
    if (body) {
        csilk_json_free(body);
    }
    if (rc != 0) {
        im_instance_respond_error(c, code, err);
        return;
    }
    respond_ok(c, out);
}

static void
api_gateway_instance_pushes_claim(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    bool          has_context = csilk_json_as_bool(csilk_json_get(body, "has_context"), true);
    const char*   ctx_updated_at = im_instance_json_string(body, "context_updated_at");
    int64_t       raw_limit = db_get_int(body, "limit");
    int           limit = raw_limit <= 0 ? 0 : (raw_limit > 10 ? 10 : (int)raw_limit);
    int64_t       raw_wait = db_get_int(body, "wait_ms");
    int           wait_ms = raw_wait <= 0 ? 0
                                          : (raw_wait > IM_CLAIM_MAX_WAIT_MS ? IM_CLAIM_MAX_WAIT_MS
                                                                             : (int)raw_wait);

    char ctx_ts_copy[64];
    ctx_ts_copy[0] = '\0';
    if (ctx_updated_at && ctx_updated_at[0]) {
        snprintf(ctx_ts_copy, sizeof(ctx_ts_copy), "%s", ctx_updated_at);
    }
    if (body) {
        csilk_json_free(body);
    }

    uint64_t      seq_before = atomic_load_explicit(&s_push_seq, memory_order_acquire);
    csilk_json_t* items = NULL;
    int           code = 1002;
    char          err[256] = {0};
    int           rc = im_push_usecase_gateway_claim(
        db_get_pool(), id, has_context, ctx_ts_copy, limit, &items, &code, err, sizeof(err));
    if (rc != 0) {
        im_instance_respond_error(c, code, err);
        return;
    }

    size_t n = items ? csilk_json_array_size(items) : 0;
    if (n > 0 || wait_ms <= 0 || csilk_ctx_get_server(c) == NULL ||
        atomic_load_explicit(&s_claim_shutting_down, memory_order_acquire) != 0) {
        csilk_json_t* wrap = csilk_json_object();
        csilk_json_add_array(wrap, "items", items ? items : csilk_json_array());
        respond_ok(c, wrap);
        return;
    }

    if (items) {
        csilk_json_free(items);
        items = NULL;
    }

    im_claim_waiter_t* w = (im_claim_waiter_t*)calloc(1, sizeof(im_claim_waiter_t));
    if (!w) {
        csilk_json_t* wrap = csilk_json_object();
        csilk_json_add_array(wrap, "items", csilk_json_array());
        respond_ok(c, wrap);
        return;
    }
    w->instance_id = id;
    w->has_context = has_context;
    w->limit = limit;
    snprintf(w->ctx_updated_at, sizeof(w->ctx_updated_at), "%s", ctx_ts_copy);
    atomic_init(&w->ref_count, 1); /* owned by csilk_ctx_defer */
    atomic_init(&w->done, 0);

    w->op = csilk_async_op_begin(
        c, (uint64_t)wait_ms, on_claim_waiter_complete, on_claim_waiter_timeout, w);
    if (!w->op) {
        free(w);
        csilk_json_t* wrap = csilk_json_object();
        csilk_json_add_array(wrap, "items", csilk_json_array());
        respond_ok(c, wrap);
        return;
    }

    if (csilk_ctx_defer(c, on_claim_waiter_defer, w) != 0) {
        csilk_async_op_cancel(w->op);
        csilk_ctx_set_async(c, 0);
        free(w);
        csilk_json_t* wrap = csilk_json_object();
        csilk_json_add_array(wrap, "items", csilk_json_array());
        respond_ok(c, wrap);
        return;
    }

    bool inserted = false;
    pthread_mutex_lock(&s_claim_lock);
    if (atomic_load_explicit(&s_claim_shutting_down, memory_order_acquire) == 0 &&
        s_claim_count < IM_CLAIM_MAX_WAITERS) {
        atomic_fetch_add_explicit(&w->ref_count, 1, memory_order_acq_rel);
        w->in_list = true;
        w->prev = NULL;
        w->next = s_claim_head;
        if (s_claim_head) {
            s_claim_head->prev = w;
        }
        s_claim_head = w;
        s_claim_count++;
        inserted = true;
    }
    pthread_mutex_unlock(&s_claim_lock);

    if (!inserted) {
        if (atomic_exchange_explicit(&w->done, 1, memory_order_acq_rel) == 0) {
            (void)csilk_async_op_complete(w->op, w);
        }
        return;
    }

    if (atomic_load_explicit(&s_push_seq, memory_order_acquire) != seq_before) {
        claim_waiter_wake_matching(id);
    }
}

static void
api_gateway_instance_push_ack(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    int64_t push_id = parse_query_int_strict(csilk_ctx_get_param(c, "push_id"), -1);
    if (id <= 0 || push_id <= 0) {
        respond_bad_request(c, "无效的实例或推送 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   result = im_instance_json_string(body, "result");
    const char*   err_msg = im_instance_json_string(body, "error");
    int64_t       raw_retry = db_get_int(body, "retry_after_sec");
    int           retry_after = raw_retry <= 0 ? 0 : (raw_retry > 300 ? 300 : (int)raw_retry);

    int  code = 1002;
    char err[256] = {0};
    int  rc = im_push_usecase_gateway_ack(
        db_get_pool(), id, push_id, result, err_msg, retry_after, &code, err, sizeof(err));
    if (body) {
        csilk_json_free(body);
    }
    (void)im_instance_ok_or_error(c, rc, code, err);
}

static void
api_gateway_instance_chat(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   im_user_id = im_instance_json_string(body, "im_user_id");
    const char*   message = im_instance_json_string(body, "message");
    const char*   image_data_uri = im_instance_json_string(body, "image_data_uri");
    if (im_user_id == NULL || im_user_id[0] == '\0' ||
        ((message == NULL || message[0] == '\0') &&
         (image_data_uri == NULL || image_data_uri[0] == '\0'))) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "im_user_id 与 message/image_data_uri 不能同时为空");
        return;
    }

    csilk_json_t* sync_data = NULL;
    int64_t       task_id = 0;
    int64_t       session_id = 0;
    bool          deduplicated = false;
    int           code = 1002;
    char          err[256] = {0};
    int           rc = im_instance_gateway_chat_ext(db_get_pool(),
                                                    id,
                                                    im_user_id,
                                                    message,
                                                    image_data_uri,
                                                    &sync_data,
                                                    &task_id,
                                                    &deduplicated,
                                                    &session_id,
                                                    &code,
                                                    err,
                                                    sizeof(err));
    if (body) {
        csilk_json_free(body);
    }
    if (rc != 0) {
        im_instance_respond_error(c, code, err);
        return;
    }
    if (sync_data != NULL) {
        respond_ok(c, sync_data);
        return;
    }
    csilk_json_t* extra = csilk_json_object();
    csilk_json_add_int(extra, "bound", 1);
    csilk_json_add_int(extra, "session_id", session_id);
    mf_async_task_respond_submitted(c, task_id, "im_chat", deduplicated, extra);
}

static void
api_gateway_instance_confirm(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   im_user_id = im_instance_json_string(body, "im_user_id");
    const char*   confirm_code = im_instance_json_string(body, "code");
    if (!im_user_id || im_user_id[0] == 0 || !confirm_code || confirm_code[0] == 0) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "im_user_id 与 code 不能为空");
        return;
    }
    char uid[256] = {0}, code_buf[32] = {0};
    strncpy(uid, im_user_id, sizeof(uid) - 1);
    strncpy(code_buf, confirm_code, sizeof(code_buf) - 1);
    if (body) {
        csilk_json_free(body);
    }

    char* reply = NULL;
    int   code = 1002;
    char  err[256] = {0};
    int   rc = im_instance_gateway_confirm(
        db_get_pool(), id, uid, code_buf, &reply, &code, err, sizeof(err));
    if (rc != 0) {
        im_instance_respond_error(c, code, err);
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "reply", reply ? reply : "");
    free(reply);
    respond_ok(c, data);
}

static void
api_gateway_instance_cancel(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    csilk_json_t* body = mf_bind_json(c);
    const char*   im_user_id = im_instance_json_string(body, "im_user_id");
    const char*   confirm_code = im_instance_json_string(body, "code");
    if (!im_user_id || im_user_id[0] == 0 || !confirm_code || confirm_code[0] == 0) {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "im_user_id 与 code 不能为空");
        return;
    }
    char uid[256] = {0}, code_buf[32] = {0};
    strncpy(uid, im_user_id, sizeof(uid) - 1);
    strncpy(code_buf, confirm_code, sizeof(code_buf) - 1);
    if (body) {
        csilk_json_free(body);
    }

    int  code = 1002;
    char err[256] = {0};
    int  rc = im_instance_gateway_cancel(db_get_pool(), id, uid, code_buf, &code, err, sizeof(err));
    if (rc != 0) {
        im_instance_respond_error(c, code, err);
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_string(data, "code", code_buf);
    csilk_json_add_string(data, "status", "cancelled");
    respond_ok(c, data);
}

static void
api_gateway_instance_pending(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    const char* raw_uid = csilk_ctx_get_query(c, "im_user_id");
    if (!raw_uid || !raw_uid[0]) {
        respond_bad_request(c, "缺少 im_user_id");
        return;
    }
    char uid[256] = {0};
    strncpy(uid, raw_uid, sizeof(uid) - 1);

    csilk_json_t* list = NULL;
    int           code = 1002;
    char          err[256] = {0};
    int           rc =
        im_instance_gateway_pending(db_get_pool(), id, uid, &list, &code, err, sizeof(err));
    if (rc != 0) {
        im_instance_respond_error(c, code, err);
        return;
    }
    csilk_json_t* data = csilk_json_object();
    csilk_json_add_object(data, "list", list ? list : csilk_json_array());
    respond_ok(c, data);
}

static void
api_gateway_instance_task(csilk_ctx_t* c)
{
    if (!gateway_auth_check(c)) {
        return;
    }
    int64_t id = im_instance_parse_id(c);
    if (id <= 0) {
        respond_bad_request(c, "无效的实例 ID");
        return;
    }
    int64_t task_id = parse_query_int_strict(csilk_ctx_get_param(c, "task_id"), -1);
    if (task_id <= 0) {
        respond_bad_request(c, "无效的任务 ID");
        return;
    }
    int           code = 1002;
    csilk_json_t* out = im_instance_gateway_task(db_get_pool(), id, task_id, &code);
    if (out == NULL) {
        im_instance_respond_error(c, code, "任务不存在");
        return;
    }
    respond_ok(c, out);
}

void
register_im_bot_instance_routes(csilk_app_t* app)
{
    im_push_usecase_register_wakeup_hook(claim_waiter_wake_matching);
    csilk_server_t* srv = app ? csilk_app_server(app) : NULL;
    pthread_mutex_lock(&s_claim_lock);
    atomic_store_explicit(&s_claim_shutting_down, 0, memory_order_release);
    if (srv) {
        union {
            csilk_server_hook_handler_t fn;
            void*                       ptr;
        } hook_u = {.fn = on_claim_server_stop};
        s_claim_server = srv;
        (void)csilk_server_remove_hook(srv, CSILK_HOOK_SERVER_STOP, hook_u.ptr);
        csilk_server_add_hook(srv, CSILK_HOOK_SERVER_STOP, hook_u.ptr);
    }
    pthread_mutex_unlock(&s_claim_lock);

    csilk_app_post(app, "/api/im/instances", api_im_instance_create);
    csilk_app_get(app, "/api/im/instances", api_im_instance_list);
    csilk_app_get(app, "/api/im/instances/:id", api_im_instance_get);
    csilk_app_post(app, "/api/im/instances/:id/relogin", api_im_instance_relogin);
    csilk_app_post(app, "/api/im/instances/:id/verify-code", api_im_instance_verify_code);
    csilk_app_post(app, "/api/im/instances/:id/enable", api_im_instance_enable);
    csilk_app_post(app, "/api/im/instances/:id/disable", api_im_instance_disable);
    csilk_app_post(app, "/api/im/instances/:id/capability", api_im_instance_set_capability);
    csilk_app_delete(app, "/api/im/instances/:id", api_im_instance_delete);

    csilk_app_get(app, "/api/gateway/im/instances", api_gateway_instance_list);
    csilk_app_get(app, "/api/gateway/im/instances/:id", api_gateway_instance_get);
    csilk_app_patch(app, "/api/gateway/im/instances/:id/status", api_gateway_instance_status);
    csilk_app_post(app, "/api/gateway/im/instances/:id/heartbeat", api_gateway_instance_heartbeat);
    csilk_app_post(
        app, "/api/gateway/im/instances/:id/pushes/claim", api_gateway_instance_pushes_claim);
    csilk_app_post(
        app, "/api/gateway/im/instances/:id/pushes/:push_id/ack", api_gateway_instance_push_ack);
    csilk_app_post(app, "/api/gateway/im/instances/:id/chat", api_gateway_instance_chat);
    csilk_app_post(app, "/api/gateway/im/instances/:id/confirm", api_gateway_instance_confirm);
    csilk_app_post(app, "/api/gateway/im/instances/:id/cancel", api_gateway_instance_cancel);
    csilk_app_get(app, "/api/gateway/im/instances/:id/pending", api_gateway_instance_pending);
    csilk_app_get(app, "/api/gateway/im/instances/:id/tasks/:task_id", api_gateway_instance_task);
}
