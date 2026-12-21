#pragma once
#include "common/pool_fwd.h"
#include "common/market_types.h"
#include <stddef.h>
#include <time.h>

/* HTTP helper using libcurl */
char* quote_engine_http_get(const char* url, const char* proxy, int timeout_sec, size_t* out_len);

/* Global proxy configuration */
void        quote_engine_set_proxy(const char* proxy);
const char* quote_engine_get_proxy(void);

/* Search across market drivers (parallel + cached) */
int  quote_engine_search(const char* keyword, market_search_item_t* out_items, int max_items);
void quote_search_select_drivers(const char* keyword,
                                 bool*       use_eastmoney,
                                 bool*       use_tencent,
                                 bool*       use_crypto,
                                 bool*       use_coingecko,
                                 bool*       use_yahoo);
void quote_search_cache_clear(void);

/* Fetch quote for a single symbol */
int
quote_engine_fetch_quote(const char* symbol, const char* source_type, market_quote_t* out_quote);

/* Fetch historical daily NAV / unadjusted close bars for a single symbol */
int quote_engine_fetch_history(const char*           symbol,
                               const char*           source_type,
                               const char*           start_date,
                               const char*           end_date,
                               market_history_bar_t* out_bars,
                               int                   max_bars,
                               int*                  out_count);

/* Test connectivity for all drivers */
int
quote_engine_test_connection(const char* proxy, char* out_msg, size_t msg_cap, int* out_latency_ms);

/* Calculate global market clocks status */
int quote_engine_calc_market_clocks(time_t               now,
                                    market_clock_item_t* out_clocks,
                                    int                  max_clocks,
                                    int*                 out_count);

/* Fetch and aggregate global market indices with in-memory caching */
int quote_engine_get_indices(const char*          category,
                             global_index_item_t* out_indices,
                             int                  max_indices,
                             int*                 out_count,
                             market_clock_item_t* out_clocks,
                             int                  max_clocks,
                             int*                 out_clock_count);

/* Synchronize global market indices directly to database, skipping closed markets when already live */
int quote_engine_sync_indices_to_db(csilk_db_pool_t* pool);

/* Force-synchronize all global market indices (including closed markets' latest close) to database */
int quote_engine_force_sync_indices_to_db(csilk_db_pool_t* pool);

/* Ensure historical daily bars for an index symbol exist in market_index_history, backfilling if needed */
int quote_engine_ensure_index_history(csilk_db_pool_t*       pool,
                                      const char* symbol,
                                      const char* start_date,
                                      const char* end_date,
                                      bool        allow_backfill);

/* Look up human-readable display name for a benchmark index symbol */
const char* quote_engine_lookup_index_name(const char* symbol);

/* Request in-flight HTTP quote calls to abort promptly during graceful shutdown */
void quote_engine_request_stop(void);
void quote_engine_reset_stop(void);
