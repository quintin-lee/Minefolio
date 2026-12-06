#include "common/db.h"
#include "config/secret.h"
#include "csilk/core/server/server.h"
#include "interfaces/http/server_bootstrap.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static minefolio_server_t* g_srv = NULL;
static int                 g_sig_pipe[2] = {-1, -1};
static atomic_bool         g_watcher_stop = false;

static void
handle_shutdown_signal(int sig)
{
    int           saved_errno = errno;
    unsigned char b = (unsigned char)sig;
    if (g_sig_pipe[1] >= 0) {
        ssize_t n = write(g_sig_pipe[1], &b, 1);
        (void)n;
    }
    errno = saved_errno;
}

static int
create_sig_pipe(void)
{
    if (pipe(g_sig_pipe) != 0) {
        return -1;
    }
    for (int i = 0; i < 2; i++) {
        int flags = fcntl(g_sig_pipe[i], F_GETFL, 0);
        if (flags == -1 || fcntl(g_sig_pipe[i], F_SETFL, flags | O_NONBLOCK) == -1) {
            close(g_sig_pipe[0]);
            close(g_sig_pipe[1]);
            g_sig_pipe[0] = -1;
            g_sig_pipe[1] = -1;
            return -1;
        }
        int fd_flags = fcntl(g_sig_pipe[i], F_GETFD, 0);
        if (fd_flags != -1) {
            (void)fcntl(g_sig_pipe[i], F_SETFD, fd_flags | FD_CLOEXEC);
        }
    }
    return 0;
}

static void*
shutdown_watcher_thread(void* arg)
{
    (void)arg;
    while (!atomic_load(&g_watcher_stop)) {
        struct pollfd pfd = {.fd = g_sig_pipe[0], .events = POLLIN, .revents = 0};
        int           rc = poll(&pfd, 1, -1);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (rc > 0 && (pfd.revents & POLLIN)) {
            char    buf[64];
            ssize_t r;
            bool    got_byte = false;
            while ((r = read(g_sig_pipe[0], buf, sizeof(buf))) > 0) {
                got_byte = true;
            }
            if (atomic_load(&g_watcher_stop)) {
                break;
            }
            if (got_byte && g_srv) {
                minefolio_server_stop(g_srv);
                break;
            }
        }
        if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
            break;
        }
    }
    return NULL;
}

int
main(int argc, char** argv)
{
    signal(SIGPIPE, SIG_IGN);

    /* 容器启动前维护子命令：自愈已应用迁移的 checksum 漂移，不依赖 psql。
       此路径在 JWT / RSA 初始化之前执行，仅需要数据库环境变量。 */
    if (argc >= 2 && strcmp(argv[1], "--heal-migration-checksums") == 0) {
        csilk_db_pool_t* heal_pool = NULL;
        if (db_init(&heal_pool) != 0 || !heal_pool) {
            fprintf(stderr, "Failed to initialize database for checksum heal\n");
            return 1;
        }
        int rc = db_heal_migration_checksums(heal_pool);
        csilk_db_pool_free(heal_pool);
        return rc == 0 ? 0 : 1;
    }

    const char* port_str =
        config_env_get("PORT", NULL, 0, config_env_get("MINEFOLIO_PORT", NULL, 0, "8080"));
    int port = port_str ? atoi(port_str) : 8080;
    if (port <= 0) {
        port = 8080;
    }

    minefolio_server_options_t opts = {
        .port = port,
        .workers = 0,
        .static_dir = NULL,
        .loopback_only = false,
        .enable_spa_fallback = false,
    };
    minefolio_server_t* srv = NULL;
    char                err_buf[512] = {0};
    if (minefolio_server_create(&opts, &srv, err_buf, sizeof(err_buf)) != 0 || !srv) {
        fprintf(stderr, "FATAL: %s\n", err_buf[0] ? err_buf : "server initialization failed");
        return 1;
    }

    g_srv = srv;
    pthread_t watcher_thread;
    bool      watcher_started = false;
    atomic_store(&g_watcher_stop, false);
    if (create_sig_pipe() == 0) {
        if (pthread_create(&watcher_thread, NULL, shutdown_watcher_thread, NULL) == 0) {
            watcher_started = true;
        } else {
            CSILK_LOG_W("Failed to start shutdown watcher thread");
            close(g_sig_pipe[0]);
            close(g_sig_pipe[1]);
            g_sig_pipe[0] = -1;
            g_sig_pipe[1] = -1;
        }
    } else {
        CSILK_LOG_W("Failed to create shutdown signal pipe");
    }

    signal(SIGTERM, handle_shutdown_signal);
    signal(SIGINT, handle_shutdown_signal);

    int run_rc = minefolio_server_run(srv);

    atomic_store(&g_watcher_stop, true);
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    if (g_sig_pipe[1] >= 0) {
        unsigned char wake = 0;
        ssize_t       n = write(g_sig_pipe[1], &wake, 1);
        (void)n;
    }
    if (watcher_started) {
        pthread_join(watcher_thread, NULL);
    }
    if (g_sig_pipe[0] >= 0) {
        close(g_sig_pipe[0]);
        g_sig_pipe[0] = -1;
    }
    if (g_sig_pipe[1] >= 0) {
        close(g_sig_pipe[1]);
        g_sig_pipe[1] = -1;
    }
    g_srv = NULL;

    minefolio_server_destroy(srv);
    return run_rc == 0 ? 0 : 1;
}
