#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    MF_DESKTOP_MODE_LOCAL = 0,
    MF_DESKTOP_MODE_REMOTE = 1
} mf_desktop_mode_t;

typedef struct mf_desktop_config_s {
    mf_desktop_mode_t mode;
    char              server_url[512];
    int               preferred_port;
    bool              minimize_to_tray;
    bool              devtools;
    int               window_width;
    int               window_height;
} mf_desktop_config_t;

void mf_desktop_config_init_defaults(mf_desktop_config_t* cfg);

int mf_desktop_normalize_server_url(const char* raw,
                                    char*       out_url,
                                    size_t      out_cap,
                                    char*       err_buf,
                                    size_t      err_cap);

void mf_desktop_extract_origin(const char* url, char* out, size_t out_cap);

bool mf_desktop_is_same_origin(const char* base_url, const char* target_uri);

int mf_desktop_config_load(const char* path, mf_desktop_config_t* cfg);

int mf_desktop_config_save(const char* path, const mf_desktop_config_t* cfg);
