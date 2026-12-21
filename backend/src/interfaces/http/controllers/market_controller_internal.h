#pragma once

#include "csilk/csilk.h"

int  market_controller_require_admin(csilk_ctx_t* c);
void api_market_backfill_all(csilk_ctx_t* c);
void api_market_backfill_single(csilk_ctx_t* c);
