#pragma once

#include "csilk/app/app.h"
#include "csilk/csilk.h"

void api_holding_import_scan(csilk_ctx_t* c);
void api_holding_import_commit(csilk_ctx_t* c);
void register_holding_import_routes(csilk_app_t* app);
