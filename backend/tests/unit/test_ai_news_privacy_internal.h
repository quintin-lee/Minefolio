#pragma once

static csilk_db_pool_t*
setup_test_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_ai_news_privacy_32b!");

    csilk_db_pool_t* pool = NULL;
    int              rc = db_init(&pool);
    assert(rc == 0 && pool != NULL);
    rc = db_run_migrations(pool);
    assert(rc == 0);
    return pool;
}

typedef struct {
    csilk_app_t*    app;
    csilk_server_t* srv;
    int             port;
    pthread_t       thread;
    atomic_int      exited;
} news_http_srv_t;

static void
news_healthz_handler(csilk_ctx_t* c)
{
    csilk_string(c, CSILK_STATUS_OK, "ok");
}

static int
pick_loopback_port(void)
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
    assert(port > 0);
    return port;
}

static int
connect_loopback(int port)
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
    return s;
}

static ssize_t
http_exchange(int port, const char* req, char* resp, size_t resp_sz)
{
    int fd = connect_loopback(port);
    if (fd < 0) {
        return -1;
    }
    size_t len = strlen(req);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, req + sent, len - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            close(fd);
            return -1;
        }
        sent += (size_t)n;
    }
    size_t total = 0;
    while (total < resp_sz - 1) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN, .revents = 0};
        int           pr = poll(&pfd, 1, 1000);
        if (pr <= 0) {
            break;
        }
        ssize_t n = recv(fd, resp + total, resp_sz - 1 - total, 0);
        if (n <= 0) {
            break;
        }
        total += (size_t)n;
    }
    resp[total] = '\0';
    close(fd);
    return (ssize_t)total;
}

static void*
news_srv_runner(void* arg)
{
    news_http_srv_t* h = (news_http_srv_t*)arg;
    csilk_app_run(h->app, h->port);
    atomic_store_explicit(&h->exited, 1, memory_order_release);
    return NULL;
}

static void
start_news_http_srv(news_http_srv_t* h)
{
    memset(h, 0, sizeof(*h));
    atomic_init(&h->exited, 0);
    h->port = pick_loopback_port();
    h->app = csilk_app_new(NULL);
    assert(h->app != NULL);
    csilk_config_t* cfg = csilk_app_config(h->app);
    assert(cfg != NULL);
    csilk_server_config_t scfg = cfg->server;
    scfg.worker_threads = 1;
    scfg.idle_timeout_ms = 5000;
    csilk_app_set_server_config(h->app, scfg);
    free(cfg);

    csilk_app_get(h->app, "/healthz", news_healthz_handler);
    csilk_app_use_group(h->app, "/api", jwt_middleware_wrapper);
    register_ai_news_routes(h->app);
    h->srv = csilk_app_server(h->app);
    assert(h->srv != NULL);
    assert(pthread_create(&h->thread, NULL, news_srv_runner, h) == 0);

    bool ready = false;
    for (int i = 0; i < 100; ++i) {
        if (atomic_load_explicit(&h->exited, memory_order_acquire) != 0) {
            break;
        }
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
stop_news_http_srv(news_http_srv_t* h)
{
    csilk_server_stop(h->srv);
    pthread_join(h->thread, NULL);
    csilk_app_free(h->app);
}

typedef struct {
    int        listen_fd;
    atomic_int stop;
    atomic_int req_count;
    atomic_int mode; /* 0: normal, 1: hang/timeout, 2: empty content */
} mock_news_openai_srv_t;

static void
send_all_fd(int fd, const char* data, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (w <= 0) {
            break;
        }
        sent += (size_t)w;
    }
}

static void*
mock_news_openai_thread(void* arg)
{
    mock_news_openai_srv_t* srv = (mock_news_openai_srv_t*)arg;
    static const char*      resp_body =
        "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":"
        "\"## 今日市场分析\\n宏观情绪偏暖，建议稳健配置核心资产。\"}}],"
        "\"usage\":{\"prompt_tokens\":12,\"completion_tokens\":10,\"total_tokens\":22}}";
    static const char* sse_body =
        "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\","
        "\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\","
        "\"content\":\"## 今日市场分析\\n宏观情绪偏暖，建议稳健配置核心资产。\"},"
        "\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\","
        "\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}],"
        "\"usage\":{\"prompt_tokens\":12,\"completion_tokens\":10,\"total_tokens\":22}}\n\n"
        "data: [DONE]\n\n";
    static const char* empty_sse_body =
        "data: {\"id\":\"chatcmpl-empty\",\"object\":\"chat.completion.chunk\","
        "\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},"
        "\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl-empty\",\"object\":\"chat.completion.chunk\","
        "\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"length\"}]}\n\n"
        "data: [DONE]\n\n";
    static const char* empty_json_body =
        "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"\"}}]}";

    while (!atomic_load(&srv->stop)) {
        struct pollfd pfd = {.fd = srv->listen_fd, .events = POLLIN, .revents = 0};
        int           pr = poll(&pfd, 1, 50);
        if (pr <= 0) {
            continue;
        }
        int cfd = accept(srv->listen_fd, NULL, NULL);
        if (cfd < 0) {
            continue;
        }
        char   buf[8192];
        size_t total = 0;
        size_t header_end = 0;
        size_t content_len = 0;
        while (total < sizeof(buf) - 1) {
            struct pollfd rpfd = {.fd = cfd, .events = POLLIN, .revents = 0};
            if (poll(&rpfd, 1, 500) <= 0) {
                break;
            }
            ssize_t n = recv(cfd, buf + total, sizeof(buf) - 1 - total, 0);
            if (n <= 0) {
                break;
            }
            total += (size_t)n;
            buf[total] = '\0';
            if (header_end == 0) {
                char* sep = strstr(buf, "\r\n\r\n");
                if (sep) {
                    header_end = (size_t)(sep - buf) + 4;
                    char* cl = strcasestr(buf, "Content-Length:");
                    if (cl && cl < sep) {
                        content_len = (size_t)atol(cl + 15);
                    }
                }
            }
            if (header_end > 0 && total >= header_end + content_len) {
                break;
            }
        }

        atomic_fetch_add(&srv->req_count, 1);
        int mode = atomic_load(&srv->mode);
        if (mode == 1) {
            for (int w = 0; w < 200 && !atomic_load(&srv->stop); w++) {
                struct pollfd hpfd = {.fd = cfd, .events = POLLIN, .revents = 0};
                int           hpr = poll(&hpfd, 1, 50);
                if (hpr > 0) {
                    char tmp[16];
                    if (recv(cfd, tmp, sizeof(tmp), MSG_PEEK | MSG_DONTWAIT) == 0) {
                        break;
                    }
                }
            }
            close(cfd);
            continue;
        }

        bool        is_stream = (strstr(buf, "\"stream\":true") != NULL ||
                                 strstr(buf, "\"stream\": true") != NULL);
        const char* body_to_send = NULL;
        const char* ctype = "application/json";
        if (mode == 2) {
            body_to_send = is_stream ? empty_sse_body : empty_json_body;
            ctype = is_stream ? "text/event-stream" : "application/json";
        } else {
            body_to_send = is_stream ? sse_body : resp_body;
            ctype = is_stream ? "text/event-stream" : "application/json";
        }

        char http_resp[2048];
        int  rlen = snprintf(http_resp,
                             sizeof(http_resp),
                             "HTTP/1.1 200 OK\r\n"
                             "Content-Type: %s\r\n"
                             "Content-Length: %zu\r\n"
                             "Connection: close\r\n\r\n%s",
                             ctype,
                             strlen(body_to_send),
                             body_to_send);
        if (rlen > 0) {
            send_all_fd(cfd, http_resp, (size_t)rlen);
        }
        close(cfd);
    }
    close(srv->listen_fd);
    srv->listen_fd = -1;
    return NULL;
}
