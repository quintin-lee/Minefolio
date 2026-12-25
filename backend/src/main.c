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

/* POSIX 信号处理器无法接收用户上下文，仅保留最小 async-signal-safe 状态：
 *   - g_sig_write_fd: self-pipe 写端 fd（-1 表示未就绪或已关闭）；
 *   - g_shutdown_requested: 兜底停机标志，即使 O_NONBLOCK pipe 写入因满缓冲或异常
 *     未能送达字节，watcher 线程也会在短超时轮询中检测到并触发优雅停机。 */
static volatile sig_atomic_t g_sig_write_fd = -1;
static volatile sig_atomic_t g_shutdown_requested = 0;

typedef struct {
    minefolio_server_t* srv;
    int                 read_fd;
    atomic_bool         stop;
} shutdown_watcher_ctx_t;

static void
handle_shutdown_signal(int sig)
{
    int           saved_errno = errno;
    unsigned char b = (unsigned char)sig;
    g_shutdown_requested = 1;
    int fd = (int)g_sig_write_fd;
    if (fd >= 0) {
        ssize_t n;
        do {
            n = write(fd, &b, 1);
        } while (n < 0 && errno == EINTR);
        /* EAGAIN/EWOULDBLOCK 表示 pipe 中已有未读唤醒字节，其他错误由
         * g_shutdown_requested 兜底；async-signal-safe 上下文不做日志输出。 */
        (void)n;
    }
    errno = saved_errno;
}

static int
create_sig_pipe(int pipe_fds[2])
{
    if (pipe(pipe_fds) != 0) {
        pipe_fds[0] = -1;
        pipe_fds[1] = -1;
        return -1;
    }
    for (int i = 0; i < 2; i++) {
        int flags = fcntl(pipe_fds[i], F_GETFL, 0);
        if (flags == -1 || fcntl(pipe_fds[i], F_SETFL, flags | O_NONBLOCK) == -1) {
            close(pipe_fds[0]);
            close(pipe_fds[1]);
            pipe_fds[0] = -1;
            pipe_fds[1] = -1;
            return -1;
        }
        int fd_flags = fcntl(pipe_fds[i], F_GETFD, 0);
        if (fd_flags != -1) {
            (void)fcntl(pipe_fds[i], F_SETFD, fd_flags | FD_CLOEXEC);
        }
    }
    return 0;
}

static void*
shutdown_watcher_thread(void* arg)
{
    shutdown_watcher_ctx_t* ctx = (shutdown_watcher_ctx_t*)arg;
    bool                    stop_triggered = false;
    while (!atomic_load(&ctx->stop)) {
        if (stop_triggered || g_shutdown_requested) {
            stop_triggered = true;
            if (ctx->srv) {
                minefolio_server_stop(ctx->srv);
            }
            struct pollfd pfd = {.fd = -1, .events = 0, .revents = 0};
            (void)poll(&pfd, 0, 20);
            continue;
        }
        struct pollfd pfd = {.fd = ctx->read_fd, .events = POLLIN, .revents = 0};
        int           rc = poll(&pfd, 1, 200);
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
            while ((r = read(ctx->read_fd, buf, sizeof(buf))) > 0) {
                got_byte = true;
            }
            if (atomic_load(&ctx->stop)) {
                break;
            }
            if (got_byte || g_shutdown_requested) {
                stop_triggered = true;
                if (ctx->srv) {
                    minefolio_server_stop(ctx->srv);
                }
                continue;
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
        config_env_get("PORT", NULL, 0, config_env_get("MINEFOLIO_PORT", NULL, 0, NULL));
    int port = 0;
    if (minefolio_server_parse_port(port_str, 8080, &port) != 0) {
        fprintf(stderr,
                "FATAL: invalid PORT/MINEFOLIO_PORT value '%s' (expected integer 1-65535)\n",
                port_str ? port_str : "");
        return 1;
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

    g_shutdown_requested = 0;
    g_sig_write_fd = -1;
    int                    sig_pipe[2] = {-1, -1};
    shutdown_watcher_ctx_t watcher_ctx = {.srv = srv, .read_fd = -1, .stop = false};
    pthread_t              watcher_thread;
    bool                   watcher_started = false;
    if (create_sig_pipe(sig_pipe) == 0) {
        watcher_ctx.read_fd = sig_pipe[0];
        g_sig_write_fd = sig_pipe[1];
        if (pthread_create(&watcher_thread, NULL, shutdown_watcher_thread, &watcher_ctx) == 0) {
            watcher_started = true;
        } else {
            CSILK_LOG_W("Failed to start shutdown watcher thread");
            g_sig_write_fd = -1;
            close(sig_pipe[0]);
            close(sig_pipe[1]);
            sig_pipe[0] = -1;
            sig_pipe[1] = -1;
        }
    } else {
        CSILK_LOG_W("Failed to create shutdown signal pipe");
    }

    if (watcher_started) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = handle_shutdown_signal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGINT, &sa, NULL);
    }

    int run_rc = minefolio_server_run(srv);

    if (watcher_started) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = SIG_DFL;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGINT, &sa, NULL);
    }
    g_sig_write_fd = -1;
    atomic_store(&watcher_ctx.stop, true);
    if (sig_pipe[1] >= 0) {
        unsigned char wake = 0;
        ssize_t       n;
        do {
            n = write(sig_pipe[1], &wake, 1);
        } while (n < 0 && errno == EINTR);
        (void)n;
    }
    if (watcher_started) {
        pthread_join(watcher_thread, NULL);
    }
    if (sig_pipe[0] >= 0) {
        close(sig_pipe[0]);
        sig_pipe[0] = -1;
    }
    if (sig_pipe[1] >= 0) {
        close(sig_pipe[1]);
        sig_pipe[1] = -1;
    }

    minefolio_server_destroy(srv);
    return run_rc == 0 ? 0 : 1;
}
