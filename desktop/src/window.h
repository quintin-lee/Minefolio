#pragma once

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct mf_desktop_window_config_s {
    char title[128];
    char url[256];
    char icon_path[PATH_MAX];
    char webkit_data_dir[PATH_MAX];
    char webkit_cache_dir[PATH_MAX];
    int  width;
    int  height;
    bool enable_devtools;
    bool minimize_to_tray;
} mf_desktop_window_config_t;

typedef int (*mf_desktop_startup_fn)(void*                       user_data,
                                     mf_desktop_window_config_t* cfg,
                                     char*                       err_buf,
                                     size_t                      err_cap);
typedef void (*mf_desktop_shutdown_fn)(void* user_data);

int mf_desktop_run_gui(int                         argc,
                       char**                      argv,
                       mf_desktop_window_config_t* cfg,
                       mf_desktop_startup_fn       on_startup,
                       mf_desktop_shutdown_fn      on_shutdown,
                       void*                       user_data);
