#pragma once

#include "csilk/csilk.h"

/** 注册由 X-Gateway-Token 鉴权的通用 IM 绑定网关托管路由 (/api/gateway/im/bindings/...). */
void register_im_bot_gateway_routes(csilk_app_t* app);
