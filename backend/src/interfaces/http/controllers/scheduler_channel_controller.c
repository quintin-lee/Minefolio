#include "interfaces/http/controllers/scheduler_controller.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "application/scheduler/dtos.h"
#include "application/scheduler/usecases.h"
#include "common/ctx.h"
#include "common/db.h"
#include "common/response.h"
#include "core/scheduler/scheduler_worker_pool.h"

void
api_scheduler_channel_get(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    csilk_json_t* resp = NULL;
    int           rc = scheduler_usecase_get_channel(db_get_pool(), user_id, &resp);
    if (rc != 0 || !resp) {
        respond_error(c, 500, "Failed to get user notification channel");
        return;
    }
    respond_ok(c, resp);
}

void
api_scheduler_channel_save(csilk_ctx_t* c)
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

    const char* ct = csilk_json_get_string(body, "channel_type");
    if (!ct || !*ct) {
        csilk_json_free(body);
        respond_bad_request(c, "Missing channel_type");
        return;
    }

    channel_save_dto_t dto;
    memset(&dto, 0, sizeof(dto));
    snprintf(dto.channel_type, sizeof(dto.channel_type), "%s", ct);

    const char* cn = csilk_json_get_string(body, "channel_name");
    if (cn) {
        snprintf(dto.channel_name, sizeof(dto.channel_name), "%s", cn);
    } else {
        snprintf(dto.channel_name, sizeof(dto.channel_name), "个人微信");
    }

    const char* wu = csilk_json_get_string(body, "webhook_url");
    if (wu) {
        snprintf(dto.webhook_url, sizeof(dto.webhook_url), "%s", wu);
    }

    const char* sk = csilk_json_get_string(body, "secret_key");
    if (sk) {
        snprintf(dto.secret_key, sizeof(dto.secret_key), "%s", sk);
    }

    csilk_json_free(body);

    int rc = scheduler_usecase_save_channel(db_get_pool(), user_id, &dto);
    if (rc == 1002) {
        respond_error(c, 1002, "不支持的推送服务类型");
        return;
    }
    if (rc != 0) {
        respond_error(c, 500, "Failed to save user notification channel");
        return;
    }

    csilk_json_t* ret = csilk_json_object();
    csilk_json_add_string(ret, "message", "Notification channel saved");
    respond_ok(c, ret);
}

#define CHANNEL_TEST_POOL_THREADS 4
#define CHANNEL_TEST_MAX_INFLIGHT 16

typedef struct {
    csilk_async_op_t* op;
    int64_t           user_id;
    atomic_int        inflight_released;
    atomic_int        cancelled;
    atomic_int        ref_count;
    int               rc;
    char              err_buf[256];
} channel_test_req_t;

static pthread_mutex_t          s_channel_test_pool_lock = PTHREAD_MUTEX_INITIALIZER;
static scheduler_worker_pool_t* s_channel_test_pool = NULL;
static csilk_server_t*          s_channel_test_server = NULL;
static atomic_int               s_channel_test_shutting_down = 0;
static atomic_int               s_channel_test_inflight = 0;
static pthread_once_t           s_channel_test_atexit_once = PTHREAD_ONCE_INIT;

static void
channel_test_release_inflight(channel_test_req_t* req)
{
    if (!req) {
        return;
    }
    if (atomic_exchange_explicit(&req->inflight_released, 1, memory_order_acq_rel) == 0) {
        atomic_fetch_sub_explicit(&s_channel_test_inflight, 1, memory_order_acq_rel);
    }
}

static void
channel_test_req_unref(channel_test_req_t* req)
{
    if (!req) {
        return;
    }
    if (atomic_fetch_sub_explicit(&req->ref_count, 1, memory_order_acq_rel) > 1) {
        return;
    }
    channel_test_release_inflight(req);
    free(req);
}

static void
channel_test_defer_cleanup(void* arg)
{
    channel_test_req_t* req = (channel_test_req_t*)arg;
    if (!req) {
        return;
    }
    atomic_store_explicit(&req->cancelled, 1, memory_order_release);
    channel_test_release_inflight(req);
    channel_test_req_unref(req);
}

static int
channel_test_is_alive(void* arg)
{
    channel_test_req_t* req = (channel_test_req_t*)arg;
    if (!req) {
        return 0;
    }
    if (atomic_load_explicit(&s_channel_test_shutting_down, memory_order_acquire) != 0) {
        return 0;
    }
    if (atomic_load_explicit(&req->cancelled, memory_order_acquire) != 0) {
        return 0;
    }
    return csilk_async_op_is_alive(req->op);
}

static void
channel_test_on_server_stop(csilk_server_t* server)
{
    pthread_mutex_lock(&s_channel_test_pool_lock);
    if (server != NULL && s_channel_test_server != server) {
        pthread_mutex_unlock(&s_channel_test_pool_lock);
        return;
    }
    atomic_store_explicit(&s_channel_test_shutting_down, 1, memory_order_release);
    scheduler_worker_pool_t* wp = s_channel_test_pool;
    s_channel_test_pool = NULL;
    s_channel_test_server = NULL;
    pthread_mutex_unlock(&s_channel_test_pool_lock);

    if (wp) {
        scheduler_worker_pool_destroy(wp);
    }
}

static void
channel_test_atexit_cleanup(void)
{
    channel_test_on_server_stop(NULL);
}

static void
channel_test_register_atexit(void)
{
    atexit(channel_test_atexit_cleanup);
}

static void
send_channel_test_async_json(csilk_ctx_t* c, int rc, const char* err_msg)
{
    if (!c || csilk_ctx_is_closed(c)) {
        return;
    }

    csilk_json_t* root = csilk_json_object();
    if (root) {
        if (rc == 0) {
            csilk_json_t* data = csilk_json_object();
            if (data) {
                csilk_json_add_string(data, "message", "测试消息已成功发送至您的微信！");
                csilk_json_add_int(root, "code", 0);
                csilk_json_add_string(root, "message", "ok");
                csilk_json_add_object(root, "data", data);
            } else {
                csilk_json_free(root);
                root = NULL;
            }
        } else {
            csilk_json_add_int(root, "code", 400);
            csilk_json_add_string(
                root, "message", (err_msg && err_msg[0]) ? err_msg : "测试消息发送失败");
        }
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
on_channel_test_complete(csilk_ctx_t* c, void* result)
{
    channel_test_req_t* req = (channel_test_req_t*)result;
    int                 rc = req ? req->rc : -1;
    char                err_buf[256];
    err_buf[0] = '\0';
    if (req && req->err_buf[0]) {
        snprintf(err_buf, sizeof(err_buf), "%s", req->err_buf);
    }
    if (req) {
        channel_test_release_inflight(req);
    }
    send_channel_test_async_json(c, rc, err_buf);
}

static void
channel_test_worker(void* arg)
{
    channel_test_req_t* req = (channel_test_req_t*)arg;
    if (!req) {
        return;
    }

    if (!channel_test_is_alive(req)) {
        channel_test_release_inflight(req);
        csilk_async_op_cancel(req->op);
        channel_test_req_unref(req);
        return;
    }

    req->rc = scheduler_usecase_test_channel_cancellable(db_get_pool(),
                                                         req->user_id,
                                                         channel_test_is_alive,
                                                         req,
                                                         req->err_buf,
                                                         sizeof(req->err_buf));

    /* Release concurrency slot immediately when work finishes, before async dispatch */
    channel_test_release_inflight(req);

    if (!channel_test_is_alive(req)) {
        csilk_async_op_cancel(req->op);
    } else {
        (void)csilk_async_op_complete(req->op, req);
    }

    channel_test_req_unref(req);
}

void
api_scheduler_channel_test(csilk_ctx_t* c)
{
    int64_t user_id = ctx_user_id(c);
    if (user_id < 0) {
        return;
    }

    if (csilk_ctx_get_server(c) == NULL) {
        char err_buf[256];
        err_buf[0] = '\0';
        int rc = scheduler_usecase_test_channel(db_get_pool(), user_id, err_buf, sizeof(err_buf));
        if (rc != 0) {
            respond_error(c, 400, err_buf[0] ? err_buf : "测试消息发送失败");
            return;
        }

        csilk_json_t* ret = csilk_json_object();
        csilk_json_add_string(ret, "message", "测试消息已成功发送至您的微信！");
        respond_ok(c, ret);
        return;
    }

    if (atomic_load_explicit(&s_channel_test_shutting_down, memory_order_acquire) != 0) {
        respond_error(c, 503, "服务正在关闭，请稍后重试");
        return;
    }

    int cur = atomic_load_explicit(&s_channel_test_inflight, memory_order_acquire);
    while (true) {
        if (cur >= CHANNEL_TEST_MAX_INFLIGHT) {
            respond_error(c, 429, "当前通道测试请求过多，请稍后再试");
            return;
        }
        if (atomic_compare_exchange_weak_explicit(&s_channel_test_inflight,
                                                  &cur,
                                                  cur + 1,
                                                  memory_order_acq_rel,
                                                  memory_order_acquire)) {
            break;
        }
    }

    channel_test_req_t* req = (channel_test_req_t*)calloc(1, sizeof(channel_test_req_t));
    if (!req) {
        atomic_fetch_sub_explicit(&s_channel_test_inflight, 1, memory_order_acq_rel);
        respond_error(c, 503, "无法分配异步测试上下文");
        return;
    }
    req->user_id = user_id;
    req->rc = -1;
    atomic_init(&req->inflight_released, 0);
    atomic_init(&req->cancelled, 0);
    atomic_init(&req->ref_count, 2); /* 1 for csilk_ctx_defer, 1 for worker */

    req->op = csilk_async_op_begin(c, 0, on_channel_test_complete, NULL, req);
    if (!req->op) {
        channel_test_release_inflight(req);
        free(req);
        respond_error(c, 503, "无法初始化异步测试请求");
        return;
    }

    if (csilk_ctx_defer(c, channel_test_defer_cleanup, req) != 0) {
        csilk_async_op_cancel(req->op);
        csilk_ctx_set_async(c, 0);
        channel_test_release_inflight(req);
        free(req);
        respond_error(c, 503, "无法注册异步测试清理");
        return;
    }

    int submit_rc = -1;
    pthread_mutex_lock(&s_channel_test_pool_lock);
    if (atomic_load_explicit(&s_channel_test_shutting_down, memory_order_acquire) == 0 &&
        s_channel_test_pool != NULL) {
        submit_rc = scheduler_worker_pool_submit(s_channel_test_pool, channel_test_worker, req);
    }
    pthread_mutex_unlock(&s_channel_test_pool_lock);

    if (submit_rc != 0) {
        atomic_store_explicit(&req->cancelled, 1, memory_order_release);
        csilk_async_op_cancel(req->op);
        csilk_ctx_set_async(c, 0);
        channel_test_release_inflight(req);
        channel_test_req_unref(req);
        respond_error(c, 503, "测试服务暂不可用，请稍后重试");
        return;
    }
}

void
mf_scheduler_channel_test_init(csilk_app_t* app)
{
    pthread_once(&s_channel_test_atexit_once, channel_test_register_atexit);
    csilk_server_t* srv = app ? csilk_app_server(app) : NULL;
    pthread_mutex_lock(&s_channel_test_pool_lock);
    atomic_store_explicit(&s_channel_test_shutting_down, 0, memory_order_release);
    if (!s_channel_test_pool) {
        s_channel_test_pool = scheduler_worker_pool_create(CHANNEL_TEST_POOL_THREADS);
    }
    if (srv) {
        union {
            csilk_server_hook_handler_t fn;
            void*                       ptr;
        } hook_u = {.fn = channel_test_on_server_stop};
        s_channel_test_server = srv;
        (void)csilk_server_remove_hook(srv, CSILK_HOOK_SERVER_STOP, hook_u.ptr);
        csilk_server_add_hook(srv, CSILK_HOOK_SERVER_STOP, hook_u.ptr);
    }
    pthread_mutex_unlock(&s_channel_test_pool_lock);
}
