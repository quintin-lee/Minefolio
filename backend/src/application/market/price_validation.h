#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include "application/market/dtos.h"
#include "core/financial/price.h"

/* 单日价格涨跌幅异常阈值（超过此比例视为错误数据，予以跳过） */
#define MF_BACKFILL_PRICE_JUMP_MAX 0.50  /* 50% */

/* 强制校正已有历史价格数据：忽略涨跌幅异常限制，以行情源数据覆盖已有错误记录 */
int market_usecase_correct_price_history(csilk_db_pool_t*                    pool,
                                         int64_t                  user_id,
                                         int64_t                  asset_id,
                                         const char*              start_date,
                                         const char*              end_date,
                                         csilk_json_t**           out_data,
                                         market_usecase_result_t* out_res);

typedef struct {
    const char* start_date;
    const char* end_date;
    int         days;
    bool        sync_fx;
    bool        force_correct;
} mf_price_backfill_opts_t;

typedef struct {
    int   bars_fetched;
    int   days_rebuilt;
    int   stale_removed;
    int   stale_preserved;
    int   prev_realigned;
    char  symbol[64];
    char  start[16];
    char  end[16];
} mf_price_backfill_result_t;

/* 内部：按 force_correct 策略回补单资产历史价格并重算 daily_pnl */
int mf_price_validation_backfill_asset(csilk_db_pool_t*                          pool,
                                       int64_t                        user_id,
                                       int64_t                        asset_id,
                                       const mf_price_backfill_opts_t* opts,
                                       mf_price_backfill_result_t*     out,
                                       market_usecase_result_t*        out_res);
