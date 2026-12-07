#pragma once

/**
 * @file sync_controller.h
 * @brief 离线增量同步 HTTP 控制器声明
 */

#include "csilk/csilk.h"

void api_sync_tombstones_list(csilk_ctx_t* c);
void register_sync_routes(csilk_app_t* app);
