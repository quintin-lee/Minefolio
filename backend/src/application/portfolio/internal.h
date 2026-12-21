#pragma once
#include "common/pool_fwd.h"

#include "core/financial/currency.h"
#include "core/financial/money.h"
#include "core/financial/price.h"
#include "domain/portfolio/entity.h"

void portfolio_internal_normalize_money_to_currency(csilk_db_pool_t*       pool,
                                                    money_t*    m,
                                                    currency_t  target_cur,
                                                    const char* tx_date);
void portfolio_internal_normalize_price_to_currency(csilk_db_pool_t*       pool,
                                                    price_t*    p,
                                                    currency_t  target_cur,
                                                    const char* tx_date);
void portfolio_internal_normalize_trade_event_currency(csilk_db_pool_t*                       pool,
                                                       mf_portfolio_trade_event_t* ev,
                                                       currency_t                  asset_cur);
