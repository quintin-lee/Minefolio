#pragma once

#include "csilk/csilk.h"
#include "application/market/dtos.h"
#include "core/financial/price.h"

/* 单日价格涨跌幅异常阈值（超过此比例视为错误数据，予以跳过） */
#define MF_BACKFILL_PRICE_JUMP_MAX 0.50  /* 50% */

/* 强制校正已有历史价格数据：忽略涨跌幅异常限制，以行情源数据覆盖已有错误记录 */
int market_usecase_correct_price_history(void*                    pool,
                                         int64_t                  user_id,
                                         int64_t                  asset_id,
                                         const char*              start_date,
                                         const char*              end_date,
                                         csilk_json_t**           out_data,
                                         market_usecase_result_t* out_res);

/* 内部：按 force_correct 策略回补单资产历史价格并重算 daily_pnl */
int mf_price_validation_backfill_asset(void*                    pool,
                                       int64_t                  user_id,
                                       int64_t                  asset_id,
                                       const char*              start_date,
                                       const char*              end_date,
                                       int                      days,
                                       bool                     sync_fx,
                                       bool                     force_correct,
                                       int*                     out_bars_fetched,
                                       int*                     out_days_rebuilt,
                                       char                     out_symbol[64],
                                       char                     out_start[16],
                                       char                     out_end[16],
                                       market_usecase_result_t* out_res);
