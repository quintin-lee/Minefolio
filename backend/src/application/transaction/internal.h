#pragma once
#include "common/pool_fwd.h"

#include "core/financial/money.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool tx_internal_is_investment_asset_type(const char* asset_type);
bool tx_internal_is_daily_pnl_tx_type(const char* tp);
int  tx_internal_validate_asset_compatibility(csilk_db_pool_t*       pool,
                                              int64_t     user_id,
                                              const char* type,
                                              int64_t     asset_id,
                                              int64_t     linked_asset_id,
                                              char*       err_buf,
                                              size_t      err_len);
int  tx_internal_validate_buy_funding_balance(csilk_db_pool_t*       pool,
                                              int64_t     user_id,
                                              const char* type,
                                              int64_t     linked_asset_id,
                                              money_t     amount,
                                              money_t     fee,
                                              const char* tx_date,
                                              bool        allow_overdraft,
                                              char*       err_buf,
                                              size_t      err_len);
