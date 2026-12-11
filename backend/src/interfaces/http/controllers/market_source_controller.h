#pragma once
#include "csilk/csilk.h"

void api_market_source_list_prefs(csilk_ctx_t* c);
void api_market_source_upsert_pref(csilk_ctx_t* c);
void api_market_source_delete_pref(csilk_ctx_t* c);
void api_market_source_health(csilk_ctx_t* c);
void api_market_source_drivers(csilk_ctx_t* c);

void register_market_source_routes(void* app);
