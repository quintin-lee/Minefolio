#include "interfaces/http/server_bootstrap.h"

#include "application/auth/usecases.h"
#include "application/scheduler/usecases.h"
#include "common/db.h"
#include "common/sse_async.h"
#include "config/key_manager.h"
#include "config/secret.h"
#include "core/ledger/ledger_engine.h"
#include "core/scheduler/scheduler_engine.h"
#include "csilk/app/app.h"
#include "csilk/core/ctx/context.h"
#include "csilk/core/ctx/response.h"
#include "csilk/core/json/json.h"
#include "csilk/core/middleware.h"
#include "dtos/request.h"
#include "infrastructure/database/instance_guard.h"
#include "interfaces/http/controllers/task_controller.h"
#include "interfaces/http/server_routes.h"
#include "interfaces/http/server_spa_static.h"
#include "middlewares/cors_middleware.h"
#include "middlewares/csrf_middleware.h"
#include "middlewares/jwt_middleware.h"
#include "middlewares/openapi_spec_middleware.h"
#include "middlewares/payload_crypto_middleware.h"
#include "middlewares/rate_limit.h"
#include "middlewares/security_headers_middleware.h"
#include "services/ai_service.h"
#include "services/market/market_scheduler.h"

#include <ctype.h>
#include <curl/curl.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum {
    MF_SRV_STATE_INIT = 0,
    MF_SRV_STATE_RUNNING = 1,
    MF_SRV_STATE_STOPPED = 2,
};

struct minefolio_server_s {
    csilk_app_t*         app;
    csilk_db_pool_t*     pool;
    mf_instance_guard_t* instance_guard;
    int                  port;
    int                  workers;
    bool                 schedulers_started;
    atomic_int           state;
    atomic_bool          stop_requested;
};

static pthread_once_t g_curl_init_once = PTHREAD_ONCE_INIT;
static CURLcode       g_curl_init_rc = CURLE_OK;

static void
do_curl_global_init(void)
{
    g_curl_init_rc = curl_global_init(CURL_GLOBAL_DEFAULT);
}

static size_t
resolve_max_body_size(const char* raw)
{
    const size_t def_sz = 25UL * 1024UL * 1024UL;
    if (!raw || !raw[0]) {
        return def_sz;
    }
    char* endp = NULL;
    errno = 0;
    unsigned long long v = strtoull(raw, &endp, 10);
    if (errno != 0 || endp == raw || *endp != '\0') {
        return def_sz;
    }
    if (v < 1024UL * 1024UL || v > 128UL * 1024UL * 1024UL) {
        return def_sz;
    }
    return (size_t)v;
}

static minefolio_server_scheduler_hooks_t g_sched_hooks = {0};

void
minefolio_server_set_scheduler_hooks(const minefolio_server_scheduler_hooks_t* hooks)
{
    if (!hooks) {
        memset(&g_sched_hooks, 0, sizeof(g_sched_hooks));
        return;
    }
    g_sched_hooks = *hooks;
}

static int
call_market_scheduler_start(csilk_db_pool_t* pool)
{
    return g_sched_hooks.market_start ? g_sched_hooks.market_start(pool)
                                      : market_scheduler_start(pool);
}

static void
call_market_scheduler_stop(void)
{
    if (g_sched_hooks.market_stop) {
        g_sched_hooks.market_stop();
    } else {
        market_scheduler_stop();
    }
}

static int
call_scheduler_engine_start(csilk_db_pool_t* pool)
{
    return g_sched_hooks.engine_start ? g_sched_hooks.engine_start(pool)
                                      : scheduler_engine_start(pool);
}

static void
call_scheduler_engine_stop(void)
{
    if (g_sched_hooks.engine_stop) {
        g_sched_hooks.engine_stop();
    } else {
        scheduler_engine_stop();
    }
}

static void
set_err(char* err_buf, size_t err_cap, const char* fmt, ...)
{
    if (!err_buf || err_cap == 0 || !fmt) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err_buf, err_cap, fmt, ap);
    va_end(ap);
}

static bool
env_flag_is_true(const char* val)
{
    if (!val || !val[0]) {
        return false;
    }
    return strcmp(val, "1") == 0 || strcasecmp(val, "true") == 0 || strcasecmp(val, "yes") == 0 ||
           strcasecmp(val, "on") == 0;
}

static void
metrics_middleware_wrapper(csilk_ctx_t* c)
{
    csilk_metrics_middleware(c, NULL);
}

void
minefolio_healthz_handler(csilk_ctx_t* c)
{
    if (!c) {
        return;
    }

    mf_instance_status_t st;
    mf_instance_guard_get_active_status(&st);

    csilk_json_t* root = csilk_json_object();
    csilk_json_add_string(root, "status", "up");
    if (st.active) {
        csilk_ctx_set_header(c, "X-Minefolio-Instance-Id", st.instance_id);
        csilk_json_add_string(root, "instance_id", st.instance_id);
        csilk_json_add_int(root, "started_at", st.started_at);
        csilk_json_add_int(root, "active_instances", (int64_t)st.active_instances);
        csilk_json_add_bool(root, "multi_replica_detected", st.multi_replica_detected);
        if (st.multi_replica_detected) {
            csilk_json_add_string(root, "warning", MF_INSTANCE_MULTI_REPLICA_WARNING);
        }
        if (st.probe_degraded) {
            csilk_json_add_bool(root, "probe_degraded", true);
        }
    }
    csilk_json(c, CSILK_STATUS_OK, root);
}

/**
 * @brief 就绪探针: 校验数据库可用性 (SELECT 1)。
 *
 * 与 /healthz (存活探针, 仅表示进程存活) 区分:
 * 数据库打不开或查询失败时返回 503, 供 nginx depends_on / 编排健康检查
 * 判定“可服务”而非仅“活着”。
 */
void
minefolio_readyz_handler(csilk_ctx_t* c)
{
    if (!c) {
        return;
    }

    csilk_json_t* root   = csilk_json_object();
    csilk_db_pool_t* pool = db_get_pool();
    bool db_ok = false;
    if (pool) {
        csilk_json_t* probe = csilk_db_query_json(pool, "SELECT 1");
        if (probe) {
            db_ok = true;
            csilk_json_free(probe);
        }
    }

    if (!db_ok) {
        csilk_json_add_string(root, "status", "not_ready");
        csilk_json_add_string(root, "db", "down");
        csilk_json(c, CSILK_STATUS_SERVICE_UNAVAILABLE, root);
        return;
    }

    csilk_json_add_string(root, "status", "ready");
    csilk_json_add_string(root, "db", "up");
    csilk_json(c, CSILK_STATUS_OK, root);
}

int
minefolio_server_parse_port(const char* raw, int default_port, int* out_port)
{
    if (!out_port || default_port < 1 || default_port > 65535) {
        return -1;
    }
    if (!raw || !raw[0]) {
        *out_port = default_port;
        return 0;
    }
    if (!isdigit((unsigned char)raw[0])) {
        return -1;
    }
    errno = 0;
    char* end = NULL;
    long  val = strtol(raw, &end, 10);
    if (errno != 0 || end == raw || *end != '\0' || val < 1 || val > 65535) {
        return -1;
    }
    *out_port = (int)val;
    return 0;
}

unsigned int
minefolio_server_resolve_read_timeout_ms(const char* env_val)
{
    if (!env_val || !env_val[0]) {
        return 0;
    }
    errno = 0;
    char* end = NULL;
    long  val = strtol(env_val, &end, 10);
    if (errno != 0 || end == env_val || *end != '\0' || val < 0 || val > 3600000L) {
        return 0;
    }
    return (unsigned int)val;
}

unsigned int
minefolio_server_read_timeout_ms(const minefolio_server_t* srv)
{
    if (!srv || !srv->app) {
        return 0;
    }
    csilk_config_t* cfg = csilk_app_config(srv->app);
    if (!cfg) {
        return 0;
    }
    unsigned int timeout = cfg->server.read_timeout_ms;
    free(cfg);
    return timeout;
}

bool
minefolio_is_loopback_ip(const char* ip)
{
    if (!ip || !ip[0]) {
        return false;
    }
    return strcmp(ip, "127.0.0.1") == 0 || strcmp(ip, "::1") == 0 ||
           strcasecmp(ip, "::ffff:127.0.0.1") == 0;
}

static void
loopback_only_middleware(csilk_ctx_t* c)
{
    bool has_xff = false;
    bool has_xreal = false;
    char xff_save[512] = {0};
    char xreal_save[256] = {0};

    const char* orig_xff = csilk_ctx_get_header(c, "X-Forwarded-For");
    if (orig_xff && orig_xff[0] != '\0') {
        snprintf(xff_save, sizeof(xff_save), "%s", orig_xff);
        has_xff = true;
        csilk_ctx_set_request_header(c, "X-Forwarded-For", "");
    }
    const char* orig_xreal = csilk_ctx_get_header(c, "X-Real-IP");
    if (orig_xreal && orig_xreal[0] != '\0') {
        snprintf(xreal_save, sizeof(xreal_save), "%s", orig_xreal);
        has_xreal = true;
        csilk_ctx_set_request_header(c, "X-Real-IP", "");
    }

    const char* ip = csilk_ctx_get_client_ip(c);
    bool        allowed = minefolio_is_loopback_ip(ip);

    if (has_xff) {
        csilk_ctx_set_request_header(c, "X-Forwarded-For", xff_save);
    }
    if (has_xreal) {
        csilk_ctx_set_request_header(c, "X-Real-IP", xreal_save);
    }

    if (!allowed) {
        CSILK_LOG_W("Loopback-only mode rejected request from '%s'", ip ? ip : "unknown");
        csilk_string(c, CSILK_STATUS_FORBIDDEN, "Forbidden");
        csilk_abort(c);
        return;
    }

    csilk_next(c);
}

int
minefolio_server_create(const minefolio_server_options_t* opts,
                        minefolio_server_t**              out_srv,
                        char*                             err_buf,
                        size_t                            err_cap)
{
    if (!opts || !out_srv || opts->port <= 0) {
        set_err(err_buf, err_cap, "Invalid server options");
        return -1;
    }
    *out_srv = NULL;

    bool                 ai_ready = false;
    bool                 sse_pool_ready = false;
    bool                 task_ready = false;
    bool                 market_sched_ready = false;
    bool                 sched_engine_ready = false;
    csilk_db_pool_t*     pool = NULL;
    mf_instance_guard_t* instance_guard = NULL;
    csilk_app_t*         app = NULL;
    minefolio_server_t*  srv = NULL;

    /* libcurl 全局初始化仅执行一次，避免多线程并发 init/cleanup。 */
    pthread_once(&g_curl_init_once, do_curl_global_init);
    if (g_curl_init_rc != CURLE_OK) {
        set_err(err_buf, err_cap, "curl_global_init failed");
        goto fail;
    }

    if (!config_secret_is_valid("JWT_SECRET")) {
        set_err(err_buf,
                err_cap,
                "JWT_SECRET is required and must not be empty or a forbidden default placeholder");
        goto fail;
    }

    if (db_init(&pool) != 0 || !pool) {
        set_err(err_buf, err_cap, "Failed to initialize database");
        goto fail;
    }
    if (db_run_migrations(pool) != 0) {
        set_err(err_buf, err_cap, "Failed to run database migrations");
        goto fail;
    }
    printf("Database initialized and migrations applied.\n");

    {
        mf_instance_guard_options_t guard_opts = {
            .start_heartbeat_thread = true,
        };
        if (mf_instance_guard_start(pool, &guard_opts, &instance_guard) == 0 && instance_guard) {
            mf_instance_status_t st;
            mf_instance_guard_get_status(instance_guard, &st);
            if (env_flag_is_true(getenv("MINEFOLIO_SINGLE_INSTANCE_STRICT")) &&
                st.multi_replica_detected) {
                set_err(err_buf,
                        err_cap,
                        "Multi-replica deployment blocked by MINEFOLIO_SINGLE_INSTANCE_STRICT "
                        "(%d active instances)",
                        st.active_instances);
                goto fail;
            }
            mf_instance_guard_set_active(instance_guard);
        }
    }

    int workers = opts->workers;
    if (workers <= 0) {
        workers = 4;
        const char* workers_env = getenv("MINEFOLIO_WORKERS");
        if (workers_env && workers_env[0]) {
            int parsed_w = atoi(workers_env);
            if (parsed_w >= 1 && parsed_w <= 16) {
                workers = parsed_w;
            }
        }
    } else if (workers > 16) {
        workers = 16;
    }

    if (auth_key_init() != 0) {
        set_err(err_buf, err_cap, "Failed to initialize RSA key pair");
        goto fail;
    }
    ledger_register_balance_hooks();
    ai_init(pool);
    ai_ready = true;
    if (mf_sse_async_pool_init(0) != 0) {
        set_err(err_buf, err_cap, "Failed to initialize AI SSE worker pool");
        goto fail;
    }
    sse_pool_ready = true;
    if (task_controller_init(pool, 4) != 0) {
        set_err(err_buf, err_cap, "Failed to initialize async task manager");
        goto fail;
    }
    task_ready = true;
    printf("RSA-2048 key pair generated for password encryption.\n");

    app = csilk_app_new(NULL);
    if (!app) {
        set_err(err_buf, err_cap, "Failed to create csilk app");
        goto fail;
    }
    mf_sse_async_attach_server(csilk_app_server(app));

    {
        char        openapi_buf[16] = {0};
        const char* openapi_val =
            config_env_get("ENABLE_OPENAPI", openapi_buf, sizeof(openapi_buf), NULL);
        int openapi_enabled = env_flag_is_true(openapi_val) ? 1 : 0;
        csilk_app_enable_openapi(app, openapi_enabled);
        mf_openapi_spec_init(openapi_enabled);
    }
    {
        csilk_config_t* scfg_wrap = csilk_app_config(app);
        if (scfg_wrap) {
            csilk_server_config_t scfg = scfg_wrap->server;
            scfg.worker_threads = workers;
            /* Align with Nginx client_max_body_size 25m so 20 MiB uploads / 10 MiB receipts /
             * 4 MiB base64 IM images are not aborted at csilk's 1 MiB default parser limit. */
            scfg.max_body_size = resolve_max_body_size(getenv("MINEFOLIO_MAX_BODY_SIZE"));
            /* csilk 默认开启 30s read_timeout_ms，但异步 SSE 流不走 _csilk_handle_post_response
             * 停止 read_timer，导致长文本输出满 30s 被服务端强断连接。默认禁用（0），
             * 如需启用可通过 MINEFOLIO_READ_TIMEOUT_MS 覆盖。 */
            scfg.read_timeout_ms =
                minefolio_server_resolve_read_timeout_ms(getenv("MINEFOLIO_READ_TIMEOUT_MS"));
            csilk_app_set_server_config(app, scfg);
            free(scfg_wrap);
        }
    }

    csilk_app_use(app, csilk_recovery_handler);
    if (opts->loopback_only) {
        csilk_app_use(app, loopback_only_middleware);
    }
    csilk_app_use(app, csilk_logger_handler);
    csilk_app_use(app, csilk_request_id_middleware);
    csilk_app_use(app, metrics_middleware_wrapper);
    csilk_app_use(app, security_headers_middleware);
    csilk_app_use(app, mf_openapi_spec_middleware);
    csilk_app_use_group(app, "/api", rate_limit_auth_middleware);

    if (!config_env_get("CORS_ORIGIN", NULL, 0, NULL)) {
        CSILK_LOG_W(
            "CORS_ORIGIN not set: serving Access-Control-Allow-Origin: * without credentials. "
            "Set CORS_ORIGIN to an allow-list origin (e.g. https://app.example.com) to "
            "permit credentialed cross-origin requests.");
    }
    csilk_app_use(app, cors_middleware_wrapper);

    csilk_app_get(app, "/healthz", minefolio_healthz_handler);
    csilk_app_get(app, "/readyz", minefolio_readyz_handler);
    csilk_app_options(app, "/api/*path", cors_preflight_handler);
    csilk_app_options(app, "/mcp", cors_preflight_handler);

    csilk_app_use_group(app, "/api", payload_crypto_middleware);

    auth_usecase_set_jwt_invalidator(jwt_middleware_invalidate_user);
    csilk_app_use_group(app, "/api", jwt_middleware_wrapper);
    csilk_app_use_group(app, "/mcp", jwt_middleware_wrapper);
    csilk_app_use_group(app, "/mcp", mcp_rate_limit_middleware);

    {
        char        csrf_buf[16] = {0};
        const char* csrf_val = config_env_get("ENABLE_CSRF", csrf_buf, sizeof(csrf_buf), NULL);
        if (env_flag_is_true(csrf_val)) {
            csilk_app_use_group(app, "/api", csrf_middleware_wrapper);
        }
    }

    minefolio_server_register_routes(app);

    if (minefolio_server_mount_static(
            app, opts->static_dir, opts->enable_spa_fallback, err_buf, err_cap) != 0) {
        goto fail;
    }

    srv = calloc(1, sizeof(*srv));
    if (!srv) {
        set_err(err_buf, err_cap, "Out of memory allocating server handle");
        goto fail;
    }

    srv->app = app;
    srv->pool = pool;
    srv->instance_guard = instance_guard;
    srv->port = opts->port;
    srv->workers = workers;
    atomic_init(&srv->state, MF_SRV_STATE_INIT);
    atomic_init(&srv->stop_requested, false);

    /* Register iLink push hooks so the scheduler engine can enqueue outbox rows,
       expire stale entries, and seed built-in jobs without including application headers. */
    scheduler_application_register_push_hooks();
    if (call_market_scheduler_start(pool) != 0) {
        set_err(err_buf, err_cap, "Failed to start market scheduler");
        goto fail;
    }
    market_sched_ready = true;
    if (call_scheduler_engine_start(pool) != 0) {
        set_err(err_buf, err_cap, "Failed to start scheduler engine");
        goto fail;
    }
    sched_engine_ready = true;
    srv->schedulers_started = true;

    *out_srv = srv;
    return 0;

fail:
    if (sched_engine_ready) {
        call_scheduler_engine_stop();
    }
    if (market_sched_ready) {
        call_market_scheduler_stop();
    }
    free(srv);
    if (sse_pool_ready) {
        mf_sse_async_pool_shutdown();
    }
    if (task_ready) {
        task_controller_shutdown();
    }
    if (app) {
        csilk_app_free(app);
    }
    if (ai_ready) {
        ai_shutdown();
    }
    if (instance_guard) {
        mf_instance_guard_stop(instance_guard);
    }
    if (pool) {
        csilk_db_pool_free(pool);
    }
    return -1;
}

int
minefolio_server_run(minefolio_server_t* srv)
{
    if (!srv || !srv->app) {
        return -1;
    }
    if (atomic_load_explicit(&srv->stop_requested, memory_order_acquire)) {
        atomic_store_explicit(&srv->state, MF_SRV_STATE_STOPPED, memory_order_release);
        return 0;
    }
    atomic_store_explicit(&srv->state, MF_SRV_STATE_RUNNING, memory_order_release);
    if (atomic_load_explicit(&srv->stop_requested, memory_order_acquire)) {
        csilk_server_t* server = csilk_app_server(srv->app);
        if (server) {
            csilk_server_stop(server);
        }
        atomic_store_explicit(&srv->state, MF_SRV_STATE_STOPPED, memory_order_release);
        return 0;
    }
    CSILK_LOG_I("Server starting: %d worker(s) on port %d", srv->workers, srv->port);
    printf("Starting Minefolio server on :%d\n", srv->port);
    int rc = csilk_app_run(srv->app, srv->port);
    atomic_store_explicit(&srv->state, MF_SRV_STATE_STOPPED, memory_order_release);
    return rc;
}

void
minefolio_server_stop(minefolio_server_t* srv)
{
    if (!srv || !srv->app) {
        return;
    }
    atomic_store_explicit(&srv->stop_requested, true, memory_order_release);
    mf_sse_async_request_stop();
    if (atomic_load_explicit(&srv->state, memory_order_acquire) != MF_SRV_STATE_RUNNING) {
        return;
    }
    csilk_server_t* server = csilk_app_server(srv->app);
    if (server) {
        csilk_server_stop(server);
    }
}

void
minefolio_server_destroy(minefolio_server_t* srv)
{
    if (!srv) {
        return;
    }
    mf_sse_async_pool_shutdown();
    if (srv->schedulers_started) {
        call_market_scheduler_stop();
        call_scheduler_engine_stop();
    }
    task_controller_shutdown();
    if (srv->app) {
        csilk_app_free(srv->app);
        srv->app = NULL;
    }
    ai_shutdown();
    if (srv->instance_guard) {
        mf_instance_guard_stop(srv->instance_guard);
        srv->instance_guard = NULL;
    }
    if (srv->pool) {
        db_wal_checkpoint(srv->pool);
        csilk_db_pool_free(srv->pool);
        srv->pool = NULL;
    }
    free(srv);
}
