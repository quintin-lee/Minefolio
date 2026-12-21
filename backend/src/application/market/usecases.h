#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include "application/market/commands.h"
#include "application/market/dtos.h"

int market_usecase_search(const search_market_cmd_t* cmd,
                          csilk_json_t**             out_list,
                          market_usecase_result_t*   out_res);

int market_usecase_quote(const fetch_quote_cmd_t* cmd,
                         csilk_json_t**           out_quote,
                         market_usecase_result_t* out_res);

int market_usecase_sync_all(csilk_db_pool_t*                    pool,
                            int64_t                  user_id,
                            int*                     out_synced,
                            int*                     out_failed,
                            market_usecase_result_t* out_res);

int market_usecase_validate_sync_single(csilk_db_pool_t*                    pool,
                                        int64_t                  user_id,
                                        int64_t                  asset_id,
                                        market_usecase_result_t* out_res);

int market_usecase_sync_single(csilk_db_pool_t*                    pool,
                               int64_t                  user_id,
                               int64_t                  asset_id,
                               csilk_json_t**           out_res_data,
                               market_usecase_result_t* out_res);

int market_usecase_price_history(csilk_db_pool_t*                    pool,
                                 int64_t                  user_id,
                                 int64_t                  asset_id,
                                 int                      limit,
                                 csilk_json_t**           out_rows,
                                 market_usecase_result_t* out_res);

int market_usecase_get_settings(csilk_json_t** out_settings, market_usecase_result_t* out_res);

int market_usecase_update_settings(const update_market_settings_cmd_t* cmd,
                                   market_usecase_result_t*            out_res);

int market_usecase_test_proxy(const char*              proxy,
                              csilk_json_t**           out_data,
                              market_usecase_result_t* out_res);

int market_usecase_get_exchange_rates(csilk_db_pool_t*                    pool,
                                      csilk_json_t**           out_rates,
                                      market_usecase_result_t* out_res);

int market_usecase_update_exchange_rate(csilk_db_pool_t*                             pool,
                                        const update_exchange_rate_cmd_t* cmd,
                                        market_usecase_result_t*          out_res);

int market_usecase_get_fx_history(const char*              currency,
                                  int                      days,
                                  csilk_json_t**           out_history,
                                  market_usecase_result_t* out_res);

int market_usecase_get_indices(csilk_db_pool_t*                    pool,
                               const char*              category,
                               csilk_json_t**           out_data,
                               market_usecase_result_t* out_res);

int market_usecase_sync_exchange_rates(csilk_json_t** out_rates, market_usecase_result_t* out_res);

int market_usecase_do_sync_user(csilk_db_pool_t* pool, int64_t user_id, int* out_synced, int* out_failed);

int market_usecase_validate_backfill_asset(csilk_db_pool_t*                    pool,
                                           int64_t                  user_id,
                                           int64_t                  asset_id,
                                           market_usecase_result_t* out_res);

int market_usecase_backfill_asset_history(csilk_db_pool_t*                    pool,
                                          int64_t                  user_id,
                                          int64_t                  asset_id,
                                          const char*              start_date,
                                          const char*              end_date,
                                          int                      days,
                                          bool                     force_correct,
                                          csilk_json_t**           out_data,
                                          market_usecase_result_t* out_res);

/* 强制校正已有历史价格数据：忽略涨跌幅异常限制，以行情源数据覆盖已有错误记录 */
int market_usecase_correct_price_history(csilk_db_pool_t*                    pool,
                                         int64_t                  user_id,
                                         int64_t                  asset_id,
                                         const char*              start_date,
                                         const char*              end_date,
                                         csilk_json_t**           out_data,
                                         market_usecase_result_t* out_res);

int market_usecase_backfill_all_history(csilk_db_pool_t*                    pool,
                                        int64_t                  user_id,
                                        const char*              start_date,
                                        const char*              end_date,
                                        int                      days,
                                        int64_t                  task_id,
                                        csilk_json_t**           out_data,
                                        market_usecase_result_t* out_res);
