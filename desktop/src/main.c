#include "desktop_env.h"
#include "embedded_server.h"
#include "window.h"

#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#ifndef MINEFOLIO_VERSION
#define MINEFOLIO_VERSION "1.5.1"
#endif

typedef struct {
    int                   preferred_port;
    const char*           override_data_dir;
    const char*           override_static_dir;
    bool                  devtools;
    bool                  minimize_to_tray;
    char                  exe_path[PATH_MAX];
    mf_embedded_server_t* server;
} desktop_app_ctx_t;

static void
print_usage(const char* prog)
{
    printf("Usage: %s [options]\n"
           "\n"
           "Options:\n"
           "  --port <N>           Preferred loopback port (default: 18480)\n"
           "  --data-dir <PATH>    Override SQLite & runtime data directory\n"
           "  --static-dir <PATH>  Override frontend dist directory\n"
           "  --devtools           Enable WebKit Inspector (F12)\n"
           "  --minimize-to-tray   Hide to system tray on window close\n"
           "  --version            Print version and exit\n"
           "  --help               Show this help message\n",
           prog ? prog : "minefolio-desktop");
}

static bool
env_is_enabled(const char* name)
{
    const char* v = getenv(name);
    if (!v || !v[0]) {
        return false;
    }
    return strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "yes") == 0;
}

static int
on_desktop_startup(void*                       user_data,
                   mf_desktop_window_config_t* cfg,
                   char*                       err_buf,
                   size_t                      err_cap)
{
    desktop_app_ctx_t* ctx = (desktop_app_ctx_t*)user_data;

    mf_desktop_paths_t paths;
    if (mf_desktop_resolve_paths(ctx->exe_path,
                                 ctx->override_data_dir,
                                 ctx->override_static_dir,
                                 &paths,
                                 err_buf,
                                 err_cap) != 0) {
        return -1;
    }

    int port = mf_desktop_pick_port(ctx->preferred_port);
    if (port <= 0) {
        snprintf(err_buf, err_cap, "Failed to bind any local loopback port");
        return -1;
    }

    if (mf_desktop_prepare_runtime(&paths, port, err_buf, err_cap) != 0) {
        return -1;
    }

    minefolio_server_options_t srv_opts = {
        .port = port,
        .workers = 2,
        .static_dir = paths.static_dir,
        .loopback_only = true,
        .enable_spa_fallback = true,
    };
    if (mf_embedded_server_start(&srv_opts, &ctx->server, err_buf, err_cap) != 0) {
        return -1;
    }

    snprintf(cfg->url, sizeof(cfg->url), "http://127.0.0.1:%d/", port);
    snprintf(cfg->icon_path, sizeof(cfg->icon_path), "%s", paths.icon_path);
    int wd_n =
        snprintf(cfg->webkit_data_dir, sizeof(cfg->webkit_data_dir), "%.4000s/webkit", paths.data_dir);
    int wc_n = snprintf(
        cfg->webkit_cache_dir, sizeof(cfg->webkit_cache_dir), "%.4000s/webkit", paths.cache_dir);
    if (wd_n <= 0 || (size_t)wd_n >= sizeof(cfg->webkit_data_dir) || wc_n <= 0 ||
        (size_t)wc_n >= sizeof(cfg->webkit_cache_dir) ||
        mf_desktop_mkdir_p(cfg->webkit_data_dir, 0700) != 0 ||
        mf_desktop_mkdir_p(cfg->webkit_cache_dir, 0700) != 0) {
        snprintf(err_buf, err_cap, "Failed to create WebKit storage directories");
        mf_embedded_server_stop(ctx->server);
        ctx->server = NULL;
        return -1;
    }

    return 0;
}

static void
on_desktop_shutdown(void* user_data)
{
    desktop_app_ctx_t* ctx = (desktop_app_ctx_t*)user_data;
    if (ctx && ctx->server) {
        mf_embedded_server_stop(ctx->server);
        ctx->server = NULL;
    }
}

int
main(int argc, char** argv)
{
    signal(SIGPIPE, SIG_IGN);

    desktop_app_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.preferred_port = 18480;
    const char* port_env = getenv("MINEFOLIO_DESKTOP_PORT");
    if (port_env && port_env[0]) {
        int p = atoi(port_env);
        if (p > 0 && p <= 65535) {
            ctx.preferred_port = p;
        }
    }
    ctx.devtools = env_is_enabled("MINEFOLIO_DESKTOP_DEVTOOLS");
    ctx.minimize_to_tray = env_is_enabled("MINEFOLIO_DESKTOP_TRAY");

    ssize_t exe_n = readlink("/proc/self/exe", ctx.exe_path, sizeof(ctx.exe_path) - 1);
    if (exe_n > 0) {
        ctx.exe_path[exe_n] = '\0';
    } else if (argc > 0 && argv[0]) {
        snprintf(ctx.exe_path, sizeof(ctx.exe_path), "%s", argv[0]);
    }

    char** gtk_argv = calloc((size_t)argc + 1, sizeof(char*));
    if (!gtk_argv) {
        return 1;
    }
    int gtk_argc = 0;
    gtk_argv[gtk_argc++] = argv[0];

    for (int i = 1; i < argc; i++) {
        const char* arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_usage(argv[0]);
            free(gtk_argv);
            return 0;
        } else if (strcmp(arg, "--version") == 0) {
            printf("minefolio-desktop %s\n", MINEFOLIO_VERSION);
            free(gtk_argv);
            return 0;
        } else if (strcmp(arg, "--devtools") == 0) {
            ctx.devtools = true;
        } else if (strcmp(arg, "--minimize-to-tray") == 0) {
            ctx.minimize_to_tray = true;
        } else if (strcmp(arg, "--port") == 0 && i + 1 < argc) {
            int p = atoi(argv[++i]);
            if (p <= 0 || p > 65535) {
                fprintf(stderr, "Invalid port: %s\n", argv[i]);
                free(gtk_argv);
                return 1;
            }
            ctx.preferred_port = p;
        } else if (strcmp(arg, "--data-dir") == 0 && i + 1 < argc) {
            ctx.override_data_dir = argv[++i];
        } else if (strcmp(arg, "--static-dir") == 0 && i + 1 < argc) {
            ctx.override_static_dir = argv[++i];
        } else {
            gtk_argv[gtk_argc++] = argv[i];
        }
    }
    gtk_argv[gtk_argc] = NULL;

    mf_desktop_window_config_t win_cfg;
    memset(&win_cfg, 0, sizeof(win_cfg));
    snprintf(win_cfg.title, sizeof(win_cfg.title), "Minefolio");
    win_cfg.width = 1280;
    win_cfg.height = 840;
    win_cfg.enable_devtools = ctx.devtools;
    win_cfg.minimize_to_tray = ctx.minimize_to_tray;

    int rc = mf_desktop_run_gui(
        gtk_argc, gtk_argv, &win_cfg, on_desktop_startup, on_desktop_shutdown, &ctx);

    free(gtk_argv);
    return rc;
}
