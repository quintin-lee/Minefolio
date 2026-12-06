#pragma once

static void
test_health_handler(csilk_ctx_t* c)
{
    csilk_string(c, CSILK_STATUS_OK, "ok");
}

static int
pick_unused_loopback_port(void)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    assert(s >= 0);
    int opt = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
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
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = htons((uint16_t)port);
    if (connect(s, (struct sockaddr*)&sin, sizeof(sin)) != 0) {
        close(s);
        return -1;
    }
    return s;
}

static int
send_all_http(int sock, const char* data, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(sock, data + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

static const char*
strcasestr_span(const char* hay, size_t hay_len, const char* needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0 || hay_len < nlen) {
        return NULL;
    }
    for (size_t i = 0; i <= hay_len - nlen; ++i) {
        if (strncasecmp(hay + i, needle, nlen) == 0) {
            return hay + i;
        }
    }
    return NULL;
}

static bool
is_http_response_complete(const char* buf, size_t len)
{
    const char* hdr_end = NULL;
    for (size_t i = 0; i + 4 <= len; ++i) {
        if (memcmp(buf + i, "\r\n\r\n", 4) == 0) {
            hdr_end = buf + i;
            break;
        }
    }
    if (!hdr_end) {
        return false;
    }
    size_t hdr_len = (size_t)(hdr_end - buf);
    size_t body_start = hdr_len + 4;

    const char* te = strcasestr_span(buf, hdr_len, "Transfer-Encoding:");
    if (te && strcasestr_span(te, hdr_len - (size_t)(te - buf), "chunked")) {
        size_t pos = body_start;
        while (pos < len) {
            const char* crlf = NULL;
            for (size_t i = pos; i + 2 <= len; ++i) {
                if (buf[i] == '\r' && buf[i + 1] == '\n') {
                    crlf = buf + i;
                    break;
                }
            }
            if (!crlf) {
                return false;
            }
            char*         endp = NULL;
            unsigned long chunk_sz = strtoul(buf + pos, &endp, 16);
            if (endp == buf + pos) {
                return false;
            }
            pos = (size_t)(crlf - buf) + 2;
            if (chunk_sz == 0) {
                if (pos + 2 <= len && buf[pos] == '\r' && buf[pos + 1] == '\n') {
                    return true;
                }
                for (size_t i = pos; i + 4 <= len; ++i) {
                    if (memcmp(buf + i, "\r\n\r\n", 4) == 0) {
                        return true;
                    }
                }
                return false;
            }
            if (len - pos < chunk_sz + 2) {
                return false;
            }
            pos += (size_t)chunk_sz + 2;
        }
        return false;
    }

    const char* cl = strcasestr_span(buf, hdr_len, "Content-Length:");
    if (cl) {
        const char* p = cl + strlen("Content-Length:");
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        unsigned long clen = strtoul(p, NULL, 10);
        return len >= body_start + (size_t)clen;
    }

    return false;
}

static ssize_t
read_http_response(int sock, char* buf, size_t size, int timeout_ms)
{
    size_t          total = 0;
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);

    while (total < size - 1) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long rem = (long)timeout_ms - mono_elapsed_ms(start, now);
        if (rem <= 0) {
            break;
        }
        struct pollfd pfd = {.fd = sock, .events = POLLIN, .revents = 0};
        int           pr = poll(&pfd, 1, (int)rem);
        if (pr <= 0) {
            if (pr < 0 && errno == EINTR) {
                continue;
            }
            break;
        }
        ssize_t n = recv(sock, buf + total, size - 1 - total, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
        buf[total] = '\0';
        if (is_http_response_complete(buf, total)) {
            break;
        }
    }
    buf[total] = '\0';
    return (ssize_t)total;
}

typedef struct {
    csilk_app_t*    app;
    csilk_server_t* srv;
    int             port;
    pthread_t       thread;
    atomic_int      exited;
    atomic_int      run_rc;
} http_test_server_t;

static void*
http_test_server_runner(void* arg)
{
    http_test_server_t* h = (http_test_server_t*)arg;
    int                 rc = csilk_app_run(h->app, h->port);
    atomic_store_explicit(&h->run_rc, rc, memory_order_release);
    atomic_store_explicit(&h->exited, 1, memory_order_release);
    return NULL;
}

static void
start_test_http_app(http_test_server_t* h)
{
    for (int attempt = 0; attempt < 3; ++attempt) {
        memset(h, 0, sizeof(*h));
        atomic_init(&h->exited, 0);
        atomic_init(&h->run_rc, 0);
        h->port = pick_unused_loopback_port();
        h->app = csilk_app_new(NULL);
        assert(h->app != NULL);

        csilk_config_t* cfg = csilk_app_config(h->app);
        assert(cfg != NULL);
        csilk_server_config_t scfg = cfg->server;
        scfg.worker_threads = 2;
        scfg.idle_timeout_ms = 10000;
        csilk_app_set_server_config(h->app, scfg);
        free(cfg);

        csilk_app_get(h->app, "/healthz", test_health_handler);
        csilk_app_use_group(h->app, "/api", jwt_middleware_wrapper);
        register_scheduler_routes(h->app);
        h->srv = csilk_app_server(h->app);
        assert(h->srv != NULL);

        assert(pthread_create(&h->thread, NULL, http_test_server_runner, h) == 0);

        bool ready = false;
        for (int wait_i = 0; wait_i < 200; ++wait_i) {
            if (atomic_load_explicit(&h->exited, memory_order_acquire) != 0) {
                break;
            }
            int fd = connect_loopback(h->port);
            if (fd >= 0) {
                const char* req =
                    "GET /healthz HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
                char resp[1024] = {0};
                if (send_all_http(fd, req, strlen(req)) == 0 &&
                    read_http_response(fd, resp, sizeof(resp), 500) > 0 &&
                    strstr(resp, "HTTP/1.1 200") != NULL) {
                    close(fd);
                    ready = true;
                    break;
                }
                close(fd);
            }
            struct timespec ts = {0, 15000000L}; /* 15ms */
            nanosleep(&ts, NULL);
        }

        if (ready) {
            return;
        }
        pthread_join(h->thread, NULL);
        csilk_app_free(h->app);
        h->app = NULL;
        h->srv = NULL;
    }
    assert(0 && "failed to start multi-worker test HTTP server");
}

static void
stop_test_http_app(http_test_server_t* h)
{
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    csilk_server_stop(h->srv);
    pthread_join(h->thread, NULL);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long elapsed_ms = mono_elapsed_ms(t0, t1);
    assert(elapsed_ms < 2000);
    csilk_app_free(h->app);
    h->app = NULL;
    h->srv = NULL;
}
