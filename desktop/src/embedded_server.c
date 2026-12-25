#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "embedded_server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

struct mf_embedded_server_s {
    minefolio_server_t* srv;
    int                 port;
    pthread_t           thread;
    bool                thread_started;
    atomic_bool         thread_exited;
    atomic_int          run_rc;
};

static void*
server_thread_fn(void* arg)
{
    mf_embedded_server_t* es = (mf_embedded_server_t*)arg;
    int                   rc = minefolio_server_run(es->srv);
    atomic_store(&es->run_rc, rc);
    atomic_store(&es->thread_exited, true);
    return NULL;
}

static bool
probe_healthz(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }

    struct timeval tv = {.tv_sec = 0, .tv_usec = 250000};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }

    const char req[] = "GET /healthz HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    size_t     sent = 0;
    while (sent < sizeof(req) - 1) {
        ssize_t w = send(fd, req + sent, (sizeof(req) - 1) - sent, 0);
        if (w <= 0) {
            close(fd);
            return false;
        }
        sent += (size_t)w;
    }

    char    resp[256] = {0};
    ssize_t r = recv(fd, resp, sizeof(resp) - 1, 0);
    close(fd);
    if (r <= 0) {
        return false;
    }
    resp[r] = '\0';

    char* eol = strchr(resp, '\n');
    if (eol) {
        *eol = '\0';
    }
    return strstr(resp, " 200 ") != NULL || strstr(resp, "200 OK") != NULL;
}

int
mf_embedded_server_start(const minefolio_server_options_t* opts,
                         mf_embedded_server_t**            out,
                         char*                             err_buf,
                         size_t                            err_cap)
{
    if (!opts || !out || opts->port <= 0) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Invalid embedded server options");
        }
        return -1;
    }
    *out = NULL;

    mf_embedded_server_t* es = calloc(1, sizeof(*es));
    if (!es) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Out of memory");
        }
        return -1;
    }
    es->port = opts->port;
    atomic_init(&es->thread_exited, false);
    atomic_init(&es->run_rc, 0);

    if (minefolio_server_create(opts, &es->srv, err_buf, err_cap) != 0 || !es->srv) {
        free(es);
        return -1;
    }

    if (pthread_create(&es->thread, NULL, server_thread_fn, es) != 0) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Failed to start server thread: %s", strerror(errno));
        }
        minefolio_server_destroy(es->srv);
        free(es);
        return -1;
    }
    es->thread_started = true;

    for (int i = 0; i < 400; i++) {
        if (probe_healthz(es->port)) {
            *out = es;
            return 0;
        }
        if (atomic_load(&es->thread_exited)) {
            if (err_buf && err_cap > 0) {
                snprintf(err_buf,
                         err_cap,
                         "Embedded server exited early (rc=%d) on 127.0.0.1:%d",
                         atomic_load(&es->run_rc),
                         es->port);
            }
            mf_embedded_server_stop(es);
            return -1;
        }
        usleep(25000);
    }

    if (err_buf && err_cap > 0) {
        snprintf(err_buf,
                 err_cap,
                 "Timed out waiting for embedded server /healthz on 127.0.0.1:%d",
                 es->port);
    }
    mf_embedded_server_stop(es);
    return -1;
}

void
mf_embedded_server_stop(mf_embedded_server_t* es)
{
    if (!es) {
        return;
    }
    if (es->srv && !atomic_load_explicit(&es->thread_exited, memory_order_acquire)) {
        minefolio_server_stop(es->srv);
    }
    if (es->thread_started) {
        pthread_join(es->thread, NULL);
        es->thread_started = false;
    }
    if (es->srv) {
        minefolio_server_destroy(es->srv);
        es->srv = NULL;
    }
    free(es);
}

int
mf_embedded_server_port(const mf_embedded_server_t* es)
{
    return es ? es->port : -1;
}
