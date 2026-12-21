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
#include "csilk/core/middleware.h"
#include "csilk/observability/admin.h"
#include "dtos/request.h"
#include "interfaces/http/controllers/account_controller.h"
#include "interfaces/http/controllers/admin_controller.h"
#include "interfaces/http/controllers/ai_controller.h"
#include "interfaces/http/controllers/ai_mcp_controller.h"
#include "interfaces/http/controllers/ai_memory_controller.h"
#include "interfaces/http/controllers/ai_news_controller.h"
#include "interfaces/http/controllers/ai_trace_controller.h"
#include "interfaces/http/controllers/asset_controller.h"
#include "interfaces/http/controllers/auth_controller.h"
#include "interfaces/http/controllers/cashflow_controller.h"
#include "interfaces/http/controllers/category_controller.h"
#include "interfaces/http/controllers/daily_expense_controller.h"
#include "interfaces/http/controllers/dca_controller.h"
#include "interfaces/http/controllers/file_controller.h"
#include "interfaces/http/controllers/holding_import_controller.h"
#include "interfaces/http/controllers/im_bot_controller.h"
#include "interfaces/http/controllers/im_bot_instance_controller.h"
#include "interfaces/http/controllers/import_export_controller.h"
#include "interfaces/http/controllers/import_rule_controller.h"
#include "interfaces/http/controllers/insight_controller.h"
#include "interfaces/http/controllers/ledger_controller.h"
#include "interfaces/http/controllers/market_controller.h"
#include "interfaces/http/controllers/mcp_server_controller.h"
#include "interfaces/http/controllers/notification_controller.h"
#include "interfaces/http/controllers/receipt_controller.h"
#include "interfaces/http/controllers/recurring_bill_controller.h"
#include "interfaces/http/controllers/report_controller.h"
#include "interfaces/http/controllers/scheduler_controller.h"
#include "interfaces/http/controllers/skill_controller.h"
#include "interfaces/http/controllers/sync_controller.h"
#include "interfaces/http/controllers/tag_controller.h"
#include "interfaces/http/controllers/task_controller.h"
#include "interfaces/http/controllers/transaction_controller.h"
#include "interfaces/http/controllers/transfer_controller.h"
#include "middlewares/cors_middleware.h"
#include "middlewares/csrf_middleware.h"
#include "middlewares/jwt_middleware.h"
#include "middlewares/openapi_spec_middleware.h"
#include "middlewares/payload_crypto_middleware.h"
#include "middlewares/rate_limit.h"
#include "middlewares/security_headers_middleware.h"
#include "services/ai_service.h"
#include "services/market/market_scheduler.h"

#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

struct minefolio_server_s {
    csilk_app_t*     app;
    csilk_db_pool_t* pool;
    int              port;
    int              workers;
    bool             schedulers_started;
};

static char g_spa_dist_dir[PATH_MAX] = {0};
static char g_spa_index_html[PATH_MAX] = {0};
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

static bool
path_has_control_or_traversal(const char* path)
{
    if (!path) {
        return true;
    }
    for (const char* p = path; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch < 0x20 || ch == 0x7f || ch == '\\') {
            return true;
        }
        if (p[0] == '.' && p[1] == '.') {
            char prev = (p == path) ? '\0' : p[-1];
            char next = p[2];
            if ((prev == '\0' || prev == '/') && (next == '\0' || next == '/')) {
                return true;
            }
        }
    }
    return false;
}

static bool
path_matches_prefix(const char* path, const char* prefix)
{
    size_t len = strlen(prefix);
    return strncmp(path, prefix, len) == 0 && (path[len] == '\0' || path[len] == '/');
}

static bool
is_reserved_non_spa_path(const char* path)
{
    return path_matches_prefix(path, "/api") || path_matches_prefix(path, "/mcp") ||
           path_matches_prefix(path, "/csilk-admin") || path_matches_prefix(path, "/healthz") ||
           path_matches_prefix(path, "/openapi.json");
}

static bool
looks_like_static_asset_path(const char* path)
{
    if (strncmp(path, "/assets/", 8) == 0) {
        return true;
    }
    const char* slash = strrchr(path, '/');
    const char* seg = slash ? slash + 1 : path;
    return strchr(seg, '.') != NULL;
}

static const char*
mime_type_for_path(const char* path)
{
    const char* dot = path ? strrchr(path, '.') : NULL;
    if (!dot) {
        return "application/octet-stream";
    }
    if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) {
        return "text/html; charset=utf-8";
    }
    if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0) {
        return "application/javascript; charset=utf-8";
    }
    if (strcasecmp(dot, ".css") == 0) {
        return "text/css; charset=utf-8";
    }
    if (strcasecmp(dot, ".json") == 0 || strcasecmp(dot, ".webmanifest") == 0) {
        return "application/json; charset=utf-8";
    }
    if (strcasecmp(dot, ".svg") == 0) {
        return "image/svg+xml";
    }
    if (strcasecmp(dot, ".png") == 0) {
        return "image/png";
    }
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) {
        return "image/jpeg";
    }
    if (strcasecmp(dot, ".gif") == 0) {
        return "image/gif";
    }
    if (strcasecmp(dot, ".webp") == 0) {
        return "image/webp";
    }
    if (strcasecmp(dot, ".ico") == 0) {
        return "image/x-icon";
    }
    if (strcasecmp(dot, ".woff") == 0) {
        return "font/woff";
    }
    if (strcasecmp(dot, ".woff2") == 0) {
        return "font/woff2";
    }
    if (strcasecmp(dot, ".ttf") == 0) {
        return "font/ttf";
    }
    if (strcasecmp(dot, ".otf") == 0) {
        return "font/otf";
    }
    if (strcasecmp(dot, ".wasm") == 0) {
        return "application/wasm";
    }
    if (strcasecmp(dot, ".txt") == 0 || strcasecmp(dot, ".map") == 0) {
        return "text/plain; charset=utf-8";
    }
    return "application/octet-stream";
}

static void
serve_local_file_sync(csilk_ctx_t* c, const char* file_path)
{
    int fd = open(file_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        csilk_string(c, CSILK_STATUS_NOT_FOUND, "Not Found");
        return;
    }

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        csilk_string(c, CSILK_STATUS_NOT_FOUND, "Not Found");
        return;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > (64ULL * 1024ULL * 1024ULL)) {
        close(fd);
        csilk_string(c, 413, "Payload Too Large");
        return;
    }

    size_t sz = (size_t)st.st_size;
    char*  buf = malloc(sz > 0 ? sz : 1);
    if (!buf) {
        close(fd);
        csilk_string(c, CSILK_STATUS_INTERNAL_SERVER_ERROR, "Out of memory");
        return;
    }

    size_t off = 0;
    while (off < sz) {
        ssize_t r = read(fd, buf + off, sz - off);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            free(buf);
            csilk_string(c, CSILK_STATUS_INTERNAL_SERVER_ERROR, "Read error");
            return;
        }
        if (r == 0) {
            sz = off;
            break;
        }
        off += (size_t)r;
    }
    close(fd);

    const char* mime = mime_type_for_path(file_path);
    csilk_ctx_set_header(c, "Content-Type", mime);
    const char* dot = strrchr(file_path, '.');
    if (dot && (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0)) {
        csilk_ctx_set_header(c, "Cache-Control", "no-cache");
    }
    csilk_status(c, CSILK_STATUS_OK);
    csilk_ctx_set_response_body_ex(c, buf, sz, CSILK_OWN_HEAP);
}

static void
spa_static_handler(csilk_ctx_t* c)
{
    const char* path = csilk_ctx_get_path(c);
    if (!path || !path[0]) {
        path = "/";
    }

    if (path_has_control_or_traversal(path)) {
        csilk_string(c, CSILK_STATUS_FORBIDDEN, "Forbidden");
        return;
    }

    if (is_reserved_non_spa_path(path)) {
        csilk_string(c, CSILK_STATUS_NOT_FOUND, "Not Found");
        return;
    }

    const char* rel = path;
    while (*rel == '/') {
        rel++;
    }
    if (*rel == '\0') {
        serve_local_file_sync(c, g_spa_index_html);
        return;
    }

    char candidate[PATH_MAX];
    int  n = snprintf(candidate, sizeof(candidate), "%s/%s", g_spa_dist_dir, rel);
    if (n < 0 || (size_t)n >= sizeof(candidate)) {
        csilk_string(c, CSILK_STATUS_FORBIDDEN, "Forbidden");
        return;
    }

    char resolved[PATH_MAX];
    if (realpath(candidate, resolved) != NULL) {
        size_t root_len = strlen(g_spa_dist_dir);
        if (strncmp(resolved, g_spa_dist_dir, root_len) != 0 ||
            (resolved[root_len] != '/' && resolved[root_len] != '\0')) {
            csilk_string(c, CSILK_STATUS_FORBIDDEN, "Forbidden");
            return;
        }
        struct stat st;
        if (stat(resolved, &st) == 0 && S_ISREG(st.st_mode)) {
            serve_local_file_sync(c, resolved);
            return;
        }
    }

    if (looks_like_static_asset_path(path)) {
        csilk_string(c, CSILK_STATUS_NOT_FOUND, "Not Found");
        return;
    }

    serve_local_file_sync(c, g_spa_index_html);
}

static const char*
resolve_default_dist_dir(const char* override_dir)
{
    if (override_dir && override_dir[0]) {
        return override_dir;
    }
    if (access("./frontend/dist", F_OK) == 0) {
        return "./frontend/dist";
    }
    if (access("../frontend/dist", F_OK) == 0) {
        return "../frontend/dist";
    }
    if (access("dist", F_OK) == 0) {
        return "dist";
    }
    return "./frontend/dist";
}

static void
register_all_routes(csilk_app_t* app)
{
    register_auth_routes(app);
    register_admin_routes(app);
    register_category_routes(app);
    register_asset_routes(app);
    register_account_routes(app);
    register_transaction_routes(app);
    register_daily_expense_routes(app);
    register_tag_routes(app);
    register_transfer_routes(app);
    register_report_routes(app);
    register_import_export_routes(app);
    register_ai_routes(app);
    register_file_routes(app);
    register_ai_trace_routes(app);
    register_market_routes(app);
    register_dca_routes(app);
    register_cashflow_routes(app);
    register_recurring_bill_routes(app);
    register_ledger_routes(app);
    register_import_rule_routes(app);
    register_receipt_routes(app);
    register_holding_import_routes(app);
    register_ai_mcp_routes(app);
    register_mcp_server_routes(app);
    register_skill_routes(app);
    register_ai_news_routes(app);
    register_im_bot_routes(app);
    register_im_bot_instance_routes(app);
    register_scheduler_routes(app);
    register_task_routes(app);
    register_insight_routes(app);
    register_ai_memory_routes(app);
    register_notification_routes(app);
    register_sync_routes(app);
    csilk_admin_serve_secure(app, "/csilk-admin", jwt_admin_middleware_wrapper);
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

    bool                curl_ready = false;
    bool                ai_ready = false;
    bool                sse_pool_ready = false;
    bool                task_ready = false;
    bool                market_sched_ready = false;
    bool                sched_engine_ready = false;
    csilk_db_pool_t*    pool = NULL;
    csilk_app_t*        app = NULL;
    minefolio_server_t* srv = NULL;

    /* libcurl 全局初始化必须在任何线程创建前显式完成：
       csilk worker/market_scheduler/AI summary/MCP 均调用 curl_easy_*，
       若依赖首次 lazy init 会形成数据竞争。 */
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        set_err(err_buf, err_cap, "curl_global_init failed");
        goto fail;
    }
    curl_ready = true;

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

    csilk_app_get(app, "/healthz", csilk_health_check_handler);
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

    register_all_routes(app);

    if (opts->enable_spa_fallback) {
        const char* dist_raw = resolve_default_dist_dir(opts->static_dir);
        if (realpath(dist_raw, g_spa_dist_dir) == NULL) {
            set_err(err_buf, err_cap, "Frontend dist directory not found: %s", dist_raw);
            goto fail;
        }
        int idx_n = snprintf(
            g_spa_index_html, sizeof(g_spa_index_html), "%s/index.html", g_spa_dist_dir);
        if (idx_n < 0 || (size_t)idx_n >= sizeof(g_spa_index_html) ||
            access(g_spa_index_html, R_OK) != 0) {
            set_err(err_buf, err_cap, "Frontend entry not found: %s/index.html", g_spa_dist_dir);
            goto fail;
        }
        csilk_app_get(app, "/", spa_static_handler);
        csilk_app_get(app, "/*path", spa_static_handler);
        CSILK_LOG_I("SPA static serving enabled: %s", g_spa_dist_dir);
    } else {
        csilk_app_static(app, "/", resolve_default_dist_dir(opts->static_dir));
    }

    srv = calloc(1, sizeof(*srv));
    if (!srv) {
        set_err(err_buf, err_cap, "Out of memory allocating server handle");
        goto fail;
    }

    srv->app = app;
    srv->pool = pool;
    srv->port = opts->port;
    srv->workers = workers;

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
    if (pool) {
        csilk_db_pool_free(pool);
    }
    if (curl_ready) {
        curl_global_cleanup();
    }
    return -1;
}

int
minefolio_server_run(minefolio_server_t* srv)
{
    if (!srv || !srv->app) {
        return -1;
    }
    CSILK_LOG_I("Server starting: %d worker(s) on port %d", srv->workers, srv->port);
    printf("Starting Minefolio server on :%d\n", srv->port);
    return csilk_app_run(srv->app, srv->port);
}

void
minefolio_server_stop(minefolio_server_t* srv)
{
    if (!srv || !srv->app) {
        return;
    }
    mf_sse_async_request_stop();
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
    if (srv->pool) {
        db_wal_checkpoint(srv->pool);
        csilk_db_pool_free(srv->pool);
        srv->pool = NULL;
    }
    curl_global_cleanup();
    free(srv);
}
