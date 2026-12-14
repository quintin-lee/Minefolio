#pragma once

static int64_t
im_instance_parse_id(csilk_ctx_t* c)
{
    return parse_query_int_strict(csilk_ctx_get_param(c, "id"), -1);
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
    csilk_ctx_set_header(c, "Content-Type", "application/json");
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
