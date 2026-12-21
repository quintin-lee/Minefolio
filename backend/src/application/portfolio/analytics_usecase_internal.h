#pragma once
#include "common/pool_fwd.h"

#include "core/financial/currency.h"
#include "core/financial/decimal.h"
#include "core/financial/money.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct analytics_tx_rec {
    int64_t    asset_id;
    char       date[16];
    char       type[32];
    currency_t currency;
    quantity_t quantity;
    money_t    amount;
    price_t    price;
    money_t    fee;
} analytics_tx_rec_t;

typedef struct analytics_px_rec {
    char   date[16];
    double price;
} analytics_px_rec_t;

typedef struct analytics_asset_state {
    int64_t             asset_id;
    currency_t          currency;
    bool                has_holding;
    quantity_t          holding_qty;
    double              holding_price;
    char                holding_nav_date[16];
    decimal_t           current_qty;
    double              last_price;
    analytics_px_rec_t* prices;
    size_t              n_prices;
    size_t              px_cursor;
} analytics_asset_state_t;

typedef struct analytics_fx_entry {
    currency_t cur;
    bool*      loaded;
    decimal_t* to_cny;
} analytics_fx_entry_t;

typedef struct analytics_fx_cache {
    csilk_db_pool_t*                 pool;
    size_t                n_days;
    analytics_fx_entry_t* entries;
    size_t                count;
    size_t                cap;
} analytics_fx_cache_t;

currency_t               analytics_parse_cur_or_cny(const char* s);
void                     analytics_copy_ymd10(const char* src, char out[16]);
void                     analytics_resolve_today_ymd(char out[16]);
bool                     analytics_is_supported_tx_type(const char* tp);
int                      analytics_cmp_tx_rec(const void* a, const void* b);
int                      analytics_cmp_bench_bar(const void* a, const void* b);
void                     analytics_fx_cache_init(analytics_fx_cache_t* cache, csilk_db_pool_t* pool, size_t n_days);
void                     analytics_fx_cache_free(analytics_fx_cache_t* cache);
decimal_t                analytics_fx_cache_convert_to_base(analytics_fx_cache_t* cache,
                                                            decimal_t             amount,
                                                            currency_t            from_cur,
                                                            currency_t            base_cur,
                                                            size_t                day_idx,
                                                            const char*           date_str);
analytics_asset_state_t* analytics_find_or_add_asset(analytics_asset_state_t** arr,
                                                     size_t*                   count,
                                                     size_t*                   cap,
                                                     int64_t                   asset_id);
void                     analytics_load_asset_price_series(csilk_db_pool_t* pool, analytics_asset_state_t* st);
decimal_t                analytics_apply_tx_to_asset(analytics_asset_state_t* st,
                                                     const analytics_tx_rec_t* tx,
                                                     bool                      has_px_on_day);
bool                     analytics_advance_asset_prices_to_date(analytics_asset_state_t* st,
                                                                const char*              date_str);
