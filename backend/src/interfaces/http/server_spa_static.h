#pragma once

#include "csilk/app/app.h"
#include <stdbool.h>
#include <stddef.h>

int minefolio_server_mount_static(csilk_app_t* app,
                                  const char*  static_dir,
                                  bool         enable_spa_fallback,
                                  char*        err_buf,
                                  size_t       err_cap);
