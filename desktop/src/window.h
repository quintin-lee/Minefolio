#pragma once

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct mf_desktop_window_config_s {
    char title[128];
    char url[512];
    char saved_remote_url[512];
    char setup_notice[512];
    char icon_path[PATH_MAX];
    char webkit_data_dir[PATH_MAX];
    char webkit_cache_dir[PATH_MAX];
    int  mode;
    int  width;
    int  height;
    bool enable_devtools;
    bool minimize_to_tray;
    bool start_in_setup;
} mf_desktop_window_config_t;

typedef int (*mf_desktop_startup_fn)(void*                       user_data,
                                     mf_desktop_window_config_t* cfg,
                                     char*                       err_buf,
                                     size_t                      err_cap);
typedef int (*mf_desktop_switch_mode_fn)(void*                       user_data,
                                         int                         target_mode,
                                         const char*                 remote_url,
                                         mf_desktop_window_config_t* cfg,
                                         char*                       err_buf,
                                         size_t                      err_cap);
typedef void (*mf_desktop_shutdown_fn)(void* user_data);

int mf_desktop_run_gui(int                         argc,
                       char**                      argv,
                       mf_desktop_window_config_t* cfg,
                       mf_desktop_startup_fn       on_startup,
                       mf_desktop_switch_mode_fn   on_switch_mode,
                       mf_desktop_shutdown_fn      on_shutdown,
                       void*                       user_data);
