#include "desktop_config.h"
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
#define MINEFOLIO_VERSION "1.6.5"
#endif

typedef struct {
    const char*           override_data_dir;
    const char*           override_static_dir;
    bool                  reset_server;
    char                  exe_path[PATH_MAX];
    char                  config_path[PATH_MAX];
    mf_desktop_paths_t    user_paths;
    mf_desktop_config_t   cfg;
    mf_embedded_server_t* server;
} desktop_app_ctx_t;

static void
print_usage(const char* prog)
{
    printf("Usage: %s [options]\n"
           "\n"
           "Options:\n"
           "  --local              Launch in local embedded engine mode\n"
           "  --url <URL>          Connect directly to remote Minefolio server (http:// or https://)\n"
           "  --config <PATH>      Override desktop.ini configuration file path\n"
           "  --reset-server       Open mode & server setup page on launch\n"
           "  --port <N>           Preferred local loopback port (default: 18480)\n"
           "  --data-dir <PATH>    Override SQLite & runtime data directory\n"
           "  --static-dir <PATH>  Override frontend dist directory\n"
           "  --devtools           Enable WebKit Inspector (F12)\n"
           "  --minimize-to-tray   Hide to system tray on window close\n"
           "  --version            Print version and exit\n"
           "  --help, -h           Show this help message\n",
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
ensure_local_server_started(desktop_app_ctx_t*          ctx,
                            mf_desktop_window_config_t* win_cfg,
                            char*                       err_buf,
                            size_t                      err_cap)
{
    if (!ctx || !win_cfg) {
        return -1;
    }

    if (ctx->server) {
        int running_port = mf_embedded_server_port(ctx->server);
        if (running_port <= 0) {
            snprintf(err_buf, err_cap, "Embedded server port is invalid");
            return -1;
        }
        snprintf(win_cfg->url, sizeof(win_cfg->url), "http://127.0.0.1:%d/", running_port);
        return 0;
    }

    mf_desktop_paths_t paths;
    if (mf_desktop_resolve_paths(ctx->exe_path,
                                 ctx->override_data_dir,
                                 ctx->override_static_dir,
                                 &paths,
                                 err_buf,
                                 err_cap) != 0) {
        return -1;
    }

    int port = mf_desktop_pick_port(ctx->cfg.preferred_port);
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

    if (!win_cfg->icon_path[0] && paths.icon_path[0]) {
        snprintf(win_cfg->icon_path, sizeof(win_cfg->icon_path), "%s", paths.icon_path);
    }
    snprintf(win_cfg->url, sizeof(win_cfg->url), "http://127.0.0.1:%d/", port);
    return 0;
}

static int
on_desktop_startup(void*                       user_data,
                   mf_desktop_window_config_t* cfg,
                   char*                       err_buf,
                   size_t                      err_cap)
{
    desktop_app_ctx_t* ctx = (desktop_app_ctx_t*)user_data;

    int wd_n = snprintf(
        cfg->webkit_data_dir, sizeof(cfg->webkit_data_dir), "%.4000s/webkit", ctx->user_paths.data_dir);
    int wc_n = snprintf(
        cfg->webkit_cache_dir, sizeof(cfg->webkit_cache_dir), "%.4000s/webkit", ctx->user_paths.cache_dir);
    if (wd_n <= 0 || (size_t)wd_n >= sizeof(cfg->webkit_data_dir) || wc_n <= 0 ||
        (size_t)wc_n >= sizeof(cfg->webkit_cache_dir) ||
        mf_desktop_mkdir_p(cfg->webkit_data_dir, 0700) != 0 ||
        mf_desktop_mkdir_p(cfg->webkit_cache_dir, 0700) != 0) {
        snprintf(err_buf, err_cap, "Failed to create WebKit storage directories");
        return -1;
    }

    if (ctx->user_paths.icon_path[0]) {
        snprintf(cfg->icon_path, sizeof(cfg->icon_path), "%s", ctx->user_paths.icon_path);
    }

    cfg->mode = (int)ctx->cfg.mode;
    snprintf(cfg->saved_remote_url, sizeof(cfg->saved_remote_url), "%s", ctx->cfg.server_url);

    if (ctx->reset_server ||
        (ctx->cfg.mode == MF_DESKTOP_MODE_REMOTE && !ctx->cfg.server_url[0])) {
        cfg->start_in_setup = true;
        cfg->url[0] = '\0';
        return 0;
    }

    if (ctx->cfg.mode == MF_DESKTOP_MODE_REMOTE) {
        snprintf(cfg->url, sizeof(cfg->url), "%s", ctx->cfg.server_url);
        return 0;
    }

    return ensure_local_server_started(ctx, cfg, err_buf, err_cap);
}

static int
on_desktop_switch_mode(void*                       user_data,
                       int                         target_mode,
                       const char*                 remote_url,
                       mf_desktop_window_config_t* cfg,
                       char*                       err_buf,
                       size_t                      err_cap)
{
    desktop_app_ctx_t* ctx = (desktop_app_ctx_t*)user_data;
    if (!ctx || !cfg) {
        return -1;
    }

    if (target_mode == MF_DESKTOP_MODE_LOCAL) {
        if (ensure_local_server_started(ctx, cfg, err_buf, err_cap) != 0) {
            return -1;
        }
        ctx->cfg.mode = MF_DESKTOP_MODE_LOCAL;
        cfg->mode = MF_DESKTOP_MODE_LOCAL;
        cfg->start_in_setup = false;
        (void)mf_desktop_config_save(ctx->config_path, &ctx->cfg);
        return 0;
    }

    char normalized[512];
    if (mf_desktop_normalize_server_url(
            remote_url, normalized, sizeof(normalized), err_buf, err_cap) != 0) {
        return -1;
    }

    if (ctx->server) {
        mf_embedded_server_stop(ctx->server);
        ctx->server = NULL;
    }
    ctx->cfg.mode = MF_DESKTOP_MODE_REMOTE;
    snprintf(ctx->cfg.server_url, sizeof(ctx->cfg.server_url), "%s", normalized);
    cfg->mode = MF_DESKTOP_MODE_REMOTE;
    snprintf(cfg->url, sizeof(cfg->url), "%s", normalized);
    snprintf(cfg->saved_remote_url, sizeof(cfg->saved_remote_url), "%s", normalized);
    cfg->start_in_setup = false;
    (void)mf_desktop_config_save(ctx->config_path, &ctx->cfg);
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
    mf_desktop_config_init_defaults(&ctx.cfg);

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

    int         cli_port = 0;
    bool        cli_devtools_set = false;
    bool        cli_tray_set = false;
    bool        cli_local = false;
    const char* cli_url = NULL;
    const char* cli_config_path = NULL;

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
        } else if (strcmp(arg, "--local") == 0) {
            cli_local = true;
            cli_url = NULL;
        } else if (strcmp(arg, "--url") == 0 && i + 1 < argc) {
            cli_url = argv[++i];
            cli_local = false;
        } else if (strcmp(arg, "--url") == 0) {
            fprintf(stderr, "--url requires a value.\n");
            free(gtk_argv);
            return 1;
        } else if (strcmp(arg, "--config") == 0 && i + 1 < argc) {
            cli_config_path = argv[++i];
        } else if (strcmp(arg, "--config") == 0) {
            fprintf(stderr, "--config requires a file path.\n");
            free(gtk_argv);
            return 1;
        } else if (strcmp(arg, "--reset-server") == 0) {
            ctx.reset_server = true;
        } else if (strcmp(arg, "--devtools") == 0) {
            cli_devtools_set = true;
        } else if (strcmp(arg, "--minimize-to-tray") == 0) {
            cli_tray_set = true;
        } else if (strcmp(arg, "--port") == 0 && i + 1 < argc) {
            int p = atoi(argv[++i]);
            if (p <= 0 || p > 65535) {
                fprintf(stderr, "Invalid port: %s\n", argv[i]);
                free(gtk_argv);
                return 1;
            }
            cli_port = p;
        } else if (strcmp(arg, "--port") == 0) {
            fprintf(stderr, "--port requires a numeric value.\n");
            free(gtk_argv);
            return 1;
        } else if (strcmp(arg, "--data-dir") == 0 && i + 1 < argc) {
            ctx.override_data_dir = argv[++i];
        } else if (strcmp(arg, "--static-dir") == 0 && i + 1 < argc) {
            ctx.override_static_dir = argv[++i];
        } else {
            gtk_argv[gtk_argc++] = argv[i];
        }
    }
    gtk_argv[gtk_argc] = NULL;

    char err_buf[512] = {0};
    if (mf_desktop_resolve_user_dirs(
            ctx.exe_path, ctx.override_data_dir, &ctx.user_paths, err_buf, sizeof(err_buf)) != 0) {
        fprintf(stderr, "Error: %s\n", err_buf[0] ? err_buf : "Failed to resolve desktop directories");
        free(gtk_argv);
        return 1;
    }

    if (cli_config_path && cli_config_path[0]) {
        if (cli_config_path[0] == '/') {
            snprintf(ctx.config_path, sizeof(ctx.config_path), "%s", cli_config_path);
        } else {
            char cwd_buf[PATH_MAX];
            if (getcwd(cwd_buf, sizeof(cwd_buf)) != NULL) {
                snprintf(ctx.config_path, sizeof(ctx.config_path), "%s/%s", cwd_buf, cli_config_path);
            } else {
                snprintf(ctx.config_path, sizeof(ctx.config_path), "%s", cli_config_path);
            }
        }
    } else {
        snprintf(ctx.config_path,
                 sizeof(ctx.config_path),
                 "%.4000s/desktop.ini",
                 ctx.user_paths.config_dir);
    }

    (void)mf_desktop_config_load(ctx.config_path, &ctx.cfg);

    const char* port_env = getenv("MINEFOLIO_DESKTOP_PORT");
    if (port_env && port_env[0]) {
        int p = atoi(port_env);
        if (p > 0 && p <= 65535) {
            ctx.cfg.preferred_port = p;
        }
    }
    if (env_is_enabled("MINEFOLIO_DESKTOP_DEVTOOLS")) {
        ctx.cfg.devtools = true;
    }
    if (env_is_enabled("MINEFOLIO_DESKTOP_TRAY")) {
        ctx.cfg.minimize_to_tray = true;
    }
    const char* env_url = getenv("MINEFOLIO_SERVER_URL");
    if (env_url && env_url[0]) {
        char norm[512];
        if (mf_desktop_normalize_server_url(env_url, norm, sizeof(norm), NULL, 0) == 0) {
            ctx.cfg.mode = MF_DESKTOP_MODE_REMOTE;
            snprintf(ctx.cfg.server_url, sizeof(ctx.cfg.server_url), "%s", norm);
        }
    }

    if (cli_port > 0) {
        ctx.cfg.preferred_port = cli_port;
    }
    if (cli_devtools_set) {
        ctx.cfg.devtools = true;
    }
    if (cli_tray_set) {
        ctx.cfg.minimize_to_tray = true;
    }
    if (cli_local) {
        ctx.cfg.mode = MF_DESKTOP_MODE_LOCAL;
        (void)mf_desktop_config_save(ctx.config_path, &ctx.cfg);
    } else if (cli_url) {
        char norm[512];
        char url_err[256] = {0};
        if (mf_desktop_normalize_server_url(
                cli_url, norm, sizeof(norm), url_err, sizeof(url_err)) != 0) {
            fprintf(stderr, "Invalid --url: %s\n", url_err[0] ? url_err : cli_url);
            free(gtk_argv);
            return 1;
        }
        ctx.cfg.mode = MF_DESKTOP_MODE_REMOTE;
        snprintf(ctx.cfg.server_url, sizeof(ctx.cfg.server_url), "%s", norm);
        (void)mf_desktop_config_save(ctx.config_path, &ctx.cfg);
    }

    mf_desktop_window_config_t win_cfg;
    memset(&win_cfg, 0, sizeof(win_cfg));
    snprintf(win_cfg.title, sizeof(win_cfg.title), "Minefolio");
    win_cfg.width = ctx.cfg.window_width > 0 ? ctx.cfg.window_width : 1280;
    win_cfg.height = ctx.cfg.window_height > 0 ? ctx.cfg.window_height : 840;
    win_cfg.enable_devtools = ctx.cfg.devtools;
    win_cfg.minimize_to_tray = ctx.cfg.minimize_to_tray;

    int rc = mf_desktop_run_gui(gtk_argc,
                                gtk_argv,
                                &win_cfg,
                                on_desktop_startup,
                                on_desktop_switch_mode,
                                on_desktop_shutdown,
                                &ctx);

    free(gtk_argv);
    return rc;
}
