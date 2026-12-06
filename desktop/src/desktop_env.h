#pragma once

#include <limits.h>
#include <stddef.h>
#include <sys/types.h>

typedef struct mf_desktop_paths_s {
    char data_dir[PATH_MAX];
    char config_dir[PATH_MAX];
    char cache_dir[PATH_MAX];
    char db_path[PATH_MAX];
    char secret_path[PATH_MAX];
    char static_dir[PATH_MAX];
    char sql_dir[PATH_MAX];
    char icon_path[PATH_MAX];
} mf_desktop_paths_t;

int mf_desktop_mkdir_p(const char* path, mode_t mode);
int mf_desktop_ensure_jwt_secret(const char* secret_file, char* out_buf, size_t out_cap);
int mf_desktop_pick_port(int preferred_port);
int mf_desktop_resolve_user_dirs(const char*         exe_path,
                                 const char*         override_data_dir,
                                 mf_desktop_paths_t* out,
                                 char*               err_buf,
                                 size_t              err_cap);
int mf_desktop_resolve_paths(const char*         exe_path,
                             const char*         override_data_dir,
                             const char*         override_static_dir,
                             mf_desktop_paths_t* out,
                             char*               err_buf,
                             size_t              err_cap);
int mf_desktop_prepare_runtime(const mf_desktop_paths_t* paths,
                               int                       port,
                               char*                     err_buf,
                               size_t                    err_cap);
