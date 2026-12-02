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

static int64_t
im_instance_parse_id(csilk_ctx_t* c)
{
    return parse_query_int_strict(csilk_get_param(c, "id"), -1);
}

static const char*
im_instance_json_string(csilk_json_t* body, const char* key)
{
    if (body == NULL || key == NULL) {
        return NULL;
    }
    return csilk_json_get_string(body, key);
}

static void
im_instance_respond_error(csilk_ctx_t* c, int code, const char* err)
{
    switch (code) {
    case 1001:
        respond_unauthorized(c);
        break;
    case 1002:
        respond_bad_request(c, err ? err : "参数错误");
        break;
    case 1003:
        respond_not_found(c);
        break;
    case 1004:
        respond_conflict(c, err ? err : "操作冲突");
        break;
    default:
        respond_error(c, code > 0 ? code : 1002, err ? err : "操作失败");
        break;
    }
}

#define IM_CLAIM_MAX_WAIT_MS 25000
#define IM_CLAIM_MAX_WAITERS 128

typedef struct im_claim_waiter_s {
    int64_t                   instance_id;
    bool                      has_context;
    int                       limit;
    char                      ctx_updated_at[64];
    csilk_async_op_t*         op;
    _Atomic int               ref_count;
    _Atomic int               done;
    bool                      in_list;
    struct im_claim_waiter_s* prev;
    struct im_claim_waiter_s* next;
} im_claim_waiter_t;

static pthread_mutex_t    s_claim_lock = PTHREAD_MUTEX_INITIALIZER;
static im_claim_waiter_t* s_claim_head = NULL;
static int                s_claim_count = 0;
static _Atomic int        s_claim_shutting_down = 0;
static _Atomic uint64_t   s_push_seq = 0;
static csilk_server_t*    s_claim_server = NULL;

static void
claim_waiter_unref(im_claim_waiter_t* w)
{
    if (!w) {
        return;
    }
    if (atomic_fetch_sub_explicit(&w->ref_count, 1, memory_order_acq_rel) == 1) {
        free(w);
    }
}

static void
claim_waiter_unlink_locked(im_claim_waiter_t* w)
{
    if (!w || !w->in_list) {
        return;
    }
    if (w->prev) {
        w->prev->next = w->next;
    } else {
        s_claim_head = w->next;
    }
    if (w->next) {
        w->next->prev = w->prev;
    }
    w->prev = NULL;
    w->next = NULL;
    w->in_list = false;
    if (s_claim_count > 0) {
        s_claim_count--;
    }
}

static void
send_claim_async_json(csilk_ctx_t* c, int code, const char* err_msg, csilk_json_t* items)
{
    if (!c || csilk_ctx_is_closed(c)) {
        if (items) {
            csilk_json_free(items);
        }
        return;
    }

    csilk_json_t* root = csilk_json_object();
    if (root) {
        if (code == 0) {
            csilk_json_t* data = csilk_json_object();
            if (data) {
                csilk_json_add_array(data, "items", items ? items : csilk_json_array());
                items = NULL;
                csilk_json_add_int(root, "code", 0);
                csilk_json_add_string(root, "message", "ok");
                csilk_json_add_object(root, "data", data);
            } else {
                csilk_json_free(root);
                root = NULL;
            }
        } else {
            csilk_json_add_int(root, "code", code > 0 ? code : 500);
            csilk_json_add_string(
                root, "message", (err_msg && err_msg[0]) ? err_msg : "claim failed");
        }
    }
    if (items) {
        csilk_json_free(items);
    }

    size_t body_len = 0;
    char*  body = root ? csilk_json_serialize(root, &body_len) : NULL;
    if (root) {
        csilk_json_free(root);
    }

    static const char kFallbackErr[] = "{\"code\":500,\"message\":\"Internal Server Error\"}";
    const char*       out_buf = body ? body : kFallbackErr;
    size_t            out_len = body ? body_len : (sizeof(kFallbackErr) - 1);

    csilk_status(c, CSILK_STATUS_OK);
    csilk_set_header(c, "Content-Type", "application/json");
    (void)csilk_response_write(c, (const uint8_t*)out_buf, out_len);
    free(body);
    csilk_response_end(c);
}

static void
claim_waiter_wake_matching(int64_t instance_id)
{
    atomic_fetch_add_explicit(&s_push_seq, 1, memory_order_acq_rel);

    im_claim_waiter_t* to_wake[IM_CLAIM_MAX_WAITERS];
    size_t             wake_n = 0;

    pthread_mutex_lock(&s_claim_lock);
    im_claim_waiter_t* cur = s_claim_head;
    while (cur && wake_n < IM_CLAIM_MAX_WAITERS) {
        im_claim_waiter_t* next = cur->next;
        if (instance_id == 0 || cur->instance_id == instance_id) {
            claim_waiter_unlink_locked(cur);
            to_wake[wake_n++] = cur;
        }
        cur = next;
    }
    pthread_mutex_unlock(&s_claim_lock);

    for (size_t i = 0; i < wake_n; ++i) {
        im_claim_waiter_t* w = to_wake[i];
        if (atomic_exchange_explicit(&w->done, 1, memory_order_acq_rel) == 0 && w->op) {
            (void)csilk_async_op_complete(w->op, w);
        }
        claim_waiter_unref(w);
    }
}

static void
on_claim_waiter_complete(csilk_ctx_t* c, void* result)
{
    im_claim_waiter_t* w = (im_claim_waiter_t*)result;
    if (!w || atomic_load_explicit(&s_claim_shutting_down, memory_order_acquire) != 0 ||
        csilk_ctx_is_closed(c)) {
        send_claim_async_json(c, 0, NULL, csilk_json_array());
        return;
    }

    csilk_json_t* items = NULL;
    int           code = 1002;
    char          err[256] = {0};
    int           rc = im_push_usecase_gateway_claim(db_get_pool(),
                                           w->instance_id,
                                           w->has_context,
                                           w->ctx_updated_at,
                                           w->limit,
                                           &items,
                                           &code,
                                           err,
                                           sizeof(err));
    if (rc != 0) {
        send_claim_async_json(c, code, err, NULL);
        return;
    }
    send_claim_async_json(c, 0, NULL, items);
}

static void
on_claim_waiter_timeout(csilk_ctx_t* c)
{
    send_claim_async_json(c, 0, NULL, csilk_json_array());
}

static void
on_claim_waiter_defer(void* arg)
{
    im_claim_waiter_t* w = (im_claim_waiter_t*)arg;
    if (!w) {
        return;
    }
    bool was_in_list = false;
    pthread_mutex_lock(&s_claim_lock);
    if (w->in_list) {
        claim_waiter_unlink_locked(w);
        was_in_list = true;
    }
    pthread_mutex_unlock(&s_claim_lock);
    if (atomic_exchange_explicit(&w->done, 1, memory_order_acq_rel) == 0 && w->op) {
        (void)csilk_async_op_cancel(w->op);
        w->op = NULL;
    }
    if (was_in_list) {
        claim_waiter_unref(w);
    }
    claim_waiter_unref(w);
}

static void
on_claim_server_stop(csilk_server_t* server)
{
    pthread_mutex_lock(&s_claim_lock);
    if (server != NULL && s_claim_server != server) {
        pthread_mutex_unlock(&s_claim_lock);
        return;
    }
    atomic_store_explicit(&s_claim_shutting_down, 1, memory_order_release);
    s_claim_server = NULL;
    pthread_mutex_unlock(&s_claim_lock);

    claim_waiter_wake_matching(0);
}

static int
im_instance_ok_or_error(csilk_ctx_t* c, int rc, int code, const char* err)
{
    if (rc == 0) {
        respond_ok_null(c);
        return 1;
    }
    im_instance_respond_error(c, code, err);
    return 0;
}

/* Owner-facing routes. */

static void
api_im_instance_create(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id <= 0) {
        return;
    }
    csilk_json_t* body = csilk_bind_json(c);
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
    csilk_json_t* body = csilk_bind_json(c);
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
    csilk_json_t* body = csilk_bind_json(c);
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
    csilk_json_t* body = csilk_bind_json(c);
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
    csilk_json_t* body = csilk_bind_json(c);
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
    csilk_json_t* body = csilk_bind_json(c);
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
    int64_t push_id = parse_query_int_strict(csilk_get_param(c, "push_id"), -1);
    if (id <= 0 || push_id <= 0) {
        respond_bad_request(c, "无效的实例或推送 ID");
        return;
    }
    csilk_json_t* body = csilk_bind_json(c);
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
    csilk_json_t* body = csilk_bind_json(c);
    const char*   im_user_id = im_instance_json_string(body, "im_user_id");
    const char*   message = im_instance_json_string(body, "message");
    if (im_user_id == NULL || im_user_id[0] == '\0' || message == NULL || message[0] == '\0') {
        if (body) {
            csilk_json_free(body);
        }
        respond_bad_request(c, "im_user_id 与 message 不能为空");
        return;
    }

    csilk_json_t* sync_data = NULL;
    int64_t       task_id = 0;
    int64_t       session_id = 0;
    bool          deduplicated = false;
    int           code = 1002;
    char          err[256] = {0};
    int           rc = im_instance_gateway_chat(db_get_pool(),
                                                id,
                                                im_user_id,
                                                message,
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
    csilk_json_t* body = csilk_bind_json(c);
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
    int64_t task_id = parse_query_int_strict(csilk_get_param(c, "task_id"), -1);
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
    csilk_app_get(app, "/api/gateway/im/instances/:id/tasks/:task_id", api_gateway_instance_task);
}
