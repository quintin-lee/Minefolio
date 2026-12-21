#pragma once
#include "common/pool_fwd.h"

#include "application/recurring/commands.h"
#include "application/recurring/dtos.h"
#include "csilk/csilk.h"
#include <stdint.h>

/**
 * @file usecases.h
 * @brief 周期账单、订阅与负债摊还应用层用例接口（pool 使用 void* 解耦基础设施头文件）
 */

int recurring_usecase_create(csilk_db_pool_t*                              pool,
                             const create_recurring_bill_cmd_t* cmd,
                             csilk_json_t**                     out_resp,
                             recurring_usecase_result_t*        out_res);

int recurring_usecase_get(csilk_db_pool_t*                       pool,
                          int64_t                     user_id,
                          int64_t                     ledger_id,
                          int64_t                     id,
                          csilk_json_t**              out_item,
                          recurring_usecase_result_t* out_res);

int recurring_usecase_list(csilk_db_pool_t*                       pool,
                           int64_t                     user_id,
                           int64_t                     ledger_id,
                           const char*                 bill_type,
                           const char*                 status,
                           int64_t                     page,
                           int64_t                     page_size,
                           csilk_json_t**              out_list,
                           int64_t*                    out_total,
                           recurring_usecase_result_t* out_res);

int recurring_usecase_update(csilk_db_pool_t*                              pool,
                             const update_recurring_bill_cmd_t* cmd,
                             recurring_usecase_result_t*        out_res);

int recurring_usecase_delete(csilk_db_pool_t*                       pool,
                           int64_t                     user_id,
                           int64_t                     ledger_id,
                           int64_t                     id,
                           recurring_usecase_result_t* out_res);

int recurring_usecase_preview_amortization(csilk_db_pool_t*                             pool,
                                           const preview_amortization_cmd_t* cmd,
                                           csilk_json_t**                    out_resp,
                                           recurring_usecase_result_t*       out_res);

int recurring_usecase_list_occurrences(csilk_db_pool_t*                       pool,
                                       int64_t                     user_id,
                                       int64_t                     ledger_id,
                                       int64_t                     bill_id,
                                       int64_t                     page,
                                       int64_t                     page_size,
                                       csilk_json_t**              out_list,
                                       int64_t*                    out_total,
                                       recurring_usecase_result_t* out_res);

int recurring_usecase_list_pending(csilk_db_pool_t*                       pool,
                                   int64_t                     user_id,
                                   int64_t                     ledger_id,
                                   csilk_json_t**              out_resp,
                                   recurring_usecase_result_t* out_res);

int recurring_usecase_confirm_occurrence(csilk_db_pool_t*                              pool,
                                         const confirm_recurring_occ_cmd_t* cmd,
                                         csilk_json_t**                     out_resp,
                                         recurring_usecase_result_t*        out_res);

int recurring_usecase_skip_occurrence(csilk_db_pool_t*                       pool,
                                      int64_t                     user_id,
                                      int64_t                     ledger_id,
                                      int64_t                     occ_id,
                                      csilk_json_t**              out_resp,
                                      recurring_usecase_result_t* out_res);

int recurring_usecase_run_daily_tick(csilk_db_pool_t*       pool,
                                     const char* today_ymd,
                                     int*        out_created,
                                     int*        out_auto_posted,
                                     int*        out_failed,
                                     int*        out_shortfalls);

int recurring_usecase_build_calendar_outflows(csilk_db_pool_t*          pool,
                                              int64_t        user_id,
                                              int64_t        ledger_id,
                                              const char*    start_ymd,
                                              const char*    end_ymd,
                                              int            horizon_days,
                                              csilk_json_t** out_events,
                                              char*          out_total_str,
                                              size_t         total_cap,
                                              csilk_json_t** out_shortfalls);
