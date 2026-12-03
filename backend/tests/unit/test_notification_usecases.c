#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "application/notification/usecases.h"
#include "common/db.h"
#include "common/jwt.h"
#include "common/ledger_utils.h"
#include "common/response.h"
#include "config/secret.h"
#include "csilk/app/app.h"
#include "csilk/csilk.h"
#include "domain/auth/repository.h"
#include "domain/notification/rules.h"
#include "interfaces/http/controllers/notification_controller.h"
#include "middlewares/jwt_middleware.h"

static const char* TEST_DB_PATH = "/tmp/test_mf_notifications.db";

static void
unlink_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);
}

static csilk_db_pool_t*
setup_db(void)
{
    unlink_db();
    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_notifications_32b!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

typedef struct {
    csilk_app_t*    app;
    csilk_server_t* srv;
    int             port;
    pthread_t       thread;
    atomic_int      exited;
} notif_http_srv_t;

static void
healthz_handler(csilk_ctx_t* c)
{
    csilk_string(c, CSILK_STATUS_OK, "ok");
}

static int
pick_port(void)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    assert(s >= 0);
    int opt = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in sin = {0};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0;
    assert(bind(s, (struct sockaddr*)&sin, sizeof(sin)) == 0);
    socklen_t len = sizeof(sin);
    assert(getsockname(s, (struct sockaddr*)&sin, &len) == 0);
    int port = ntohs(sin.sin_port);
    close(s);
    return port;
}

static ssize_t
http_exchange(int port, const char* req, char* resp, size_t resp_sz)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        return -1;
    }
    struct sockaddr_in sin = {0};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = htons((uint16_t)port);
    if (connect(s, (struct sockaddr*)&sin, sizeof(sin)) != 0) {
        close(s);
        return -1;
    }
    size_t len = strlen(req);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(s, req + sent, len - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            close(s);
            return -1;
        }
        sent += (size_t)n;
    }
    size_t total = 0;
    while (total < resp_sz - 1) {
        struct pollfd pfd = {.fd = s, .events = POLLIN, .revents = 0};
        if (poll(&pfd, 1, 1000) <= 0) {
            break;
        }
        ssize_t n = recv(s, resp + total, resp_sz - 1 - total, 0);
        if (n <= 0) {
            break;
        }
        total += (size_t)n;
    }
    resp[total] = '\0';
    close(s);
    return (ssize_t)total;
}

static void*
srv_runner(void* arg)
{
    notif_http_srv_t* h = (notif_http_srv_t*)arg;
    csilk_app_run(h->app, h->port);
    atomic_store_explicit(&h->exited, 1, memory_order_release);
    return NULL;
}

static void
start_http_srv(notif_http_srv_t* h)
{
    memset(h, 0, sizeof(*h));
    atomic_init(&h->exited, 0);
    h->port = pick_port();
    h->app = csilk_app_new(NULL);
    assert(h->app != NULL);
    csilk_config_t* cfg = csilk_app_config(h->app);
    assert(cfg != NULL);
    csilk_server_config_t scfg = cfg->server;
    scfg.worker_threads = 1;
    scfg.idle_timeout_ms = 5000;
    csilk_app_set_server_config(h->app, scfg);
    free(cfg);

    csilk_app_get(h->app, "/healthz", healthz_handler);
    csilk_app_use_group(h->app, "/api", jwt_middleware_wrapper);
    register_notification_routes(h->app);
    h->srv = csilk_app_server(h->app);
    assert(h->srv != NULL);
    assert(pthread_create(&h->thread, NULL, srv_runner, h) == 0);

    bool ready = false;
    for (int i = 0; i < 100; ++i) {
        char resp[512];
        if (http_exchange(h->port,
                          "GET /healthz HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n",
                          resp,
                          sizeof(resp)) > 0 &&
            strstr(resp, "HTTP/1.1 200") != NULL) {
            ready = true;
            break;
        }
        struct timespec ts = {0, 15000000L};
        nanosleep(&ts, NULL);
    }
    assert(ready);
}

static void
stop_http_srv(notif_http_srv_t* h)
{
    csilk_server_stop(h->srv);
    pthread_join(h->thread, NULL);
    csilk_app_free(h->app);
}

static void
test_domain_rules(void)
{
    assert(mf_notification_rule_valid_category("scheduler"));
    assert(mf_notification_rule_valid_category("market_pulse"));
    assert(mf_notification_rule_valid_category("insight"));
    assert(mf_notification_rule_valid_category("dca"));
    assert(mf_notification_rule_valid_category("task"));
    assert(mf_notification_rule_valid_category("ledger"));
    assert(mf_notification_rule_valid_category("system"));
    assert(!mf_notification_rule_valid_category("unknown"));
    assert(!mf_notification_rule_valid_category(""));

    assert(mf_notification_rule_valid_severity("info"));
    assert(mf_notification_rule_valid_severity("success"));
    assert(mf_notification_rule_valid_severity("warning"));
    assert(mf_notification_rule_valid_severity("error"));
    assert(!mf_notification_rule_valid_severity("critical"));

    assert(mf_notification_rule_valid_action_url(""));
    assert(mf_notification_rule_valid_action_url("/news"));
    assert(mf_notification_rule_valid_action_url("/plans?tab=pending"));
    assert(!mf_notification_rule_valid_action_url("https://evil.example/"));
    assert(!mf_notification_rule_valid_action_url("//evil.example/path"));
    assert(!mf_notification_rule_valid_action_url("news"));
    assert(!mf_notification_rule_valid_action_url("/news\r\nInject: 1"));

    /* UTF-8 安全截断：7 字节中文在 max_bytes=7 时应截断为 2 个汉字 (6 字节) */
    char out[16];
    mf_notification_rule_sanitize_text("中文测试", out, sizeof(out), 7);
    assert(strcmp(out, "中文") == 0);
    printf("PASS: test_domain_rules\n");
}

int
main(void)
{
    printf("Running test_notification_usecases...\n");
    test_domain_rules();

    csilk_db_pool_t* pool = setup_db();

    int64_t alice_id = 0, bob_id = 0;
    assert(mf_auth_repo_create(pool, "notif_alice", "hash_pw_123456", &alice_id) == 0 &&
           alice_id > 0);
    assert(mf_auth_repo_create(pool, "notif_bob", "hash_pw_123456", &bob_id) == 0 && bob_id > 0);
    int64_t alice_lid = ledger_get_default(pool, alice_id);
    assert(alice_lid > 0);

    char a_s[32], b_s[32], al_s[32];
    snprintf(a_s, sizeof(a_s), "%lld", (long long)alice_id);
    snprintf(b_s, sizeof(b_s), "%lld", (long long)bob_id);
    snprintf(al_s, sizeof(al_s), "%lld", (long long)alice_lid);

    /* 创建第二个账本用于验证多账本筛选与 ledger_name 回填 */
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledgers (owner_id, name, currency, is_default) "
               "VALUES (?, '美股账本', 'USD', 0)",
               (const char*[]){a_s, NULL}) == 0);
    csilk_json_t* l2r = csilk_db_query_param_json(
        pool,
        "SELECT id FROM ledgers WHERE owner_id = ? AND is_default = 0 ORDER BY id DESC LIMIT 1",
        (const char*[]){a_s, NULL});
    assert(l2r && csilk_json_array_size(l2r) == 1);
    int64_t alice_lid2 = db_get_int(csilk_json_array_get(l2r, 0), "id");
    csilk_json_free(l2r);
    char al2_s[32];
    snprintf(al2_s, sizeof(al2_s), "%lld", (long long)alice_lid2);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
               (const char*[]){al2_s, a_s, NULL}) == 0);

    /* 1. 发射与 dedup_key 幂等性 */
    int64_t                 id1 = 0, id1_dup = 0, id2 = 0, id_sys = 0;
    notification_emit_cmd_t cmd1 = {
        .user_id = alice_id,
        .ledger_id = alice_lid,
        .category = "market_pulse",
        .severity = "info",
        .title = "每日市场脉搏",
        .content = "宏观情绪稳健",
        .action_url = "/news",
        .dedup_key = "pulse:2026-12-03:1",
    };
    assert(notification_usecase_emit(pool, &cmd1, &id1) == 0 && id1 > 0);
    assert(notification_usecase_emit(pool, &cmd1, &id1_dup) == 1 && id1_dup == id1);

    /* 非法 action_url 自动被清理为空，但消息仍落库 */
    notification_emit_cmd_t cmd2 = {
        .user_id = alice_id,
        .ledger_id = alice_lid2,
        .category = "dca",
        .severity = "warning",
        .title = "定投到期提醒",
        .content = "请确认执行",
        .action_url = "https://evil.example/phish",
        .dedup_key = "",
    };
    assert(notification_usecase_emit(pool, &cmd2, &id2) == 0 && id2 > 0);

    notification_emit_cmd_t cmd_sys = {
        .user_id = alice_id,
        .ledger_id = 0,
        .category = "system",
        .severity = "success",
        .title = "系统通知",
        .content = "全局系统消息",
        .action_url = "/settings",
        .dedup_key = "",
    };
    assert(notification_usecase_emit(pool, &cmd_sys, &id_sys) == 0 && id_sys > 0);

    /* 2. 全账本与按账本未读计数及列表查询 */
    assert(notification_usecase_unread_count(pool, alice_id, 0) == 3);
    assert(notification_usecase_unread_count(pool, alice_id, alice_lid) == 2); /* lid + global */
    assert(notification_usecase_unread_count(pool, bob_id, 0) == 0);

    csilk_json_t* list_all = NULL;
    assert(notification_usecase_list(pool, alice_id, 0, NULL, false, 1, 10, &list_all) == 0);
    assert(db_get_int(list_all, "total") == 3);
    assert(db_get_int(list_all, "unread_count") == 3);
    const csilk_json_t* arr = csilk_json_get(list_all, "list");
    assert(arr && csilk_json_array_size((csilk_json_t*)arr) == 3);
    /* 检查 id2 对应项的 ledger_name 与清理后的 action_url */
    bool found_l2 = false;
    for (size_t i = 0; i < csilk_json_array_size((csilk_json_t*)arr); i++) {
        csilk_json_t* item = csilk_json_array_get((csilk_json_t*)arr, i);
        if (db_get_int(item, "id") == id2) {
            found_l2 = true;
            assert(strcmp(csilk_json_get_string(item, "ledger_name"), "美股账本") == 0);
            assert(strcmp(csilk_json_get_string(item, "action_url"), "") == 0);
        }
    }
    assert(found_l2);
    csilk_json_free(list_all);

    /* 3. 跨用户隔离 + 单条已读/删除 */
    assert(notification_usecase_mark_read(pool, bob_id, id1) == 1);
    assert(notification_usecase_delete(pool, bob_id, id1) == 1);
    assert(notification_usecase_mark_read(pool, alice_id, id1) == 0);
    assert(notification_usecase_unread_count(pool, alice_id, 0) == 2);

    /* 4. 过期自动清理验证：已读超 30 天 & 未读超 90 天 */
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO notifications (user_id, ledger_id, category, severity, title, "
               "is_read, created_at) VALUES (?, 0, 'system', 'info', 'old_read', 1, '2020-01-01 00:00:00')",
               (const char*[]){a_s, NULL}) == 0);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO notifications (user_id, ledger_id, category, severity, title, "
               "is_read, created_at) VALUES (?, 0, 'system', 'info', 'old_unread', 0, '2020-01-01 00:00:00')",
               (const char*[]){a_s, NULL}) == 0);
    assert(notification_usecase_purge_expired(pool, 30, 90) == 0);
    csilk_json_t* chk_old = csilk_db_query_param_json(
        pool,
        "SELECT COUNT(*) AS cnt FROM notifications WHERE user_id = ? AND title IN ('old_read','old_unread')",
        (const char*[]){a_s, NULL});
    assert(chk_old && db_get_int(csilk_json_array_get(chk_old, 0), "cnt") == 0);
    csilk_json_free(chk_old);

    /* 5. HTTP 控制器端到端验证（6 个路由无静态/参数冲突） */
    signal(SIGPIPE, SIG_IGN);
    csilk_json_t* urows = csilk_db_query_param_json(
        pool, "SELECT token_version FROM users WHERE id=?", (const char*[]){a_s, NULL});
    int tv_a = (int)db_get_int(csilk_json_array_get(urows, 0), "token_version");
    csilk_json_free(urows);
    csilk_json_t* brows = csilk_db_query_param_json(
        pool, "SELECT token_version FROM users WHERE id=?", (const char*[]){b_s, NULL});
    int tv_b = (int)db_get_int(csilk_json_array_get(brows, 0), "token_version");
    csilk_json_free(brows);

    char* jwt_a = jwt_generate_token(NULL, alice_id, tv_a);
    char* jwt_b = jwt_generate_token(NULL, bob_id, tv_b);
    assert(jwt_a && jwt_b);

    notif_http_srv_t h;
    start_http_srv(&h);

    char req[1024];
    char resp[8192];

    /* 5a. GET /api/notifications/unread-count */
    snprintf(req,
             sizeof(req),
             "GET /api/notifications/unread-count HTTP/1.1\r\n"
             "Host: localhost\r\nAuthorization: Bearer %s\r\nConnection: close\r\n\r\n",
             jwt_a);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":0") != NULL);
    assert(strstr(resp, "\"unread_count\":2") != NULL);

    /* 5b. GET /api/notifications?unread_only=1&ledger_id=alice_lid2 */
    snprintf(req,
             sizeof(req),
             "GET /api/notifications?unread_only=1&ledger_id=%lld HTTP/1.1\r\n"
             "Host: localhost\r\nAuthorization: Bearer %s\r\nConnection: close\r\n\r\n",
             (long long)alice_lid2,
             jwt_a);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":0") != NULL);
    assert(strstr(resp, "定投到期提醒") != NULL);

    /* 5c. 非账本成员 Bob 访问 Alice 的 ledger_id -> 1004 */
    snprintf(req,
             sizeof(req),
             "GET /api/notifications?ledger_id=%lld HTTP/1.1\r\n"
             "Host: localhost\r\nAuthorization: Bearer %s\r\nConnection: close\r\n\r\n",
             (long long)alice_lid,
             jwt_b);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":1004") != NULL);

    /* 5d. POST /api/notifications/:id/read */
    snprintf(req,
             sizeof(req),
             "POST /api/notifications/%lld/read HTTP/1.1\r\n"
             "Host: localhost\r\nAuthorization: Bearer %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
             (long long)id2,
             jwt_a);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":0") != NULL);
    assert(strstr(resp, "\"is_read\":1") != NULL);

    /* 5e. POST /api/notifications/read-all */
    snprintf(req,
             sizeof(req),
             "POST /api/notifications/read-all HTTP/1.1\r\n"
             "Host: localhost\r\nAuthorization: Bearer %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
             jwt_a);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":0") != NULL);
    assert(strstr(resp, "\"updated\":1") != NULL);

    /* 5f. DELETE /api/notifications/:id */
    snprintf(req,
             sizeof(req),
             "DELETE /api/notifications/%lld HTTP/1.1\r\n"
             "Host: localhost\r\nAuthorization: Bearer %s\r\nConnection: close\r\n\r\n",
             (long long)id2,
             jwt_a);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":0") != NULL);
    assert(strstr(resp, "\"deleted\":true") != NULL);

    /* 5g. DELETE /api/notifications/read */
    snprintf(req,
             sizeof(req),
             "DELETE /api/notifications/read HTTP/1.1\r\n"
             "Host: localhost\r\nAuthorization: Bearer %s\r\nConnection: close\r\n\r\n",
             jwt_a);
    memset(resp, 0, sizeof(resp));
    assert(http_exchange(h.port, req, resp, sizeof(resp)) > 0);
    assert(strstr(resp, "\"code\":0") != NULL);
    assert(strstr(resp, "\"deleted\":2") != NULL);

    stop_http_srv(&h);
    free(jwt_a);
    free(jwt_b);
    csilk_db_pool_free(pool);
    unlink_db();

    printf("PASS: test_notification_usecases completed successfully\n");
    return 0;
}
