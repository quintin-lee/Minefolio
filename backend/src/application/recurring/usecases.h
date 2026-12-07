#pragma once

#include "application/recurring/commands.h"
#include "application/recurring/dtos.h"
#include "csilk/csilk.h"
#include <stdint.h>

/**
 * @file usecases.h
 * @brief 周期账单、订阅与负债摊还应用层用例接口（pool 使用 void* 解耦基础设施头文件）
 */

int recurring_usecase_create(void*                              pool,
                             const create_recurring_bill_cmd_t* cmd,
                             csilk_json_t**                     out_resp,
                             recurring_usecase_result_t*        out_res);

int recurring_usecase_get(void*                       pool,
                          int64_t                     user_id,
                          int64_t                     ledger_id,
                          int64_t                     id,
                          csilk_json_t**              out_item,
                          recurring_usecase_result_t* out_res);

int recurring_usecase_list(void*                       pool,
                           int64_t                     user_id,
                           int64_t                     ledger_id,
                           const char*                 bill_type,
                           const char*                 status,
                           int64_t                     page,
                           int64_t                     page_size,
                           csilk_json_t**              out_list,
                           int64_t*                    out_total,
                           recurring_usecase_result_t* out_res);

int recurring_usecase_update(void*                              pool,
                             const update_recurring_bill_cmd_t* cmd,
                             recurring_usecase_result_t*        out_res);

int recurring_usecase_delete(void*                       pool,
                           int64_t                     user_id,
                           int64_t                     ledger_id,
                           int64_t                     id,
                           recurring_usecase_result_t* out_res);

int recurring_usecase_preview_amortization(void*                             pool,
                                           const preview_amortization_cmd_t* cmd,
                                           csilk_json_t**                    out_resp,
                                           recurring_usecase_result_t*       out_res);

int recurring_usecase_list_occurrences(void*                       pool,
                                       int64_t                     user_id,
                                       int64_t                     ledger_id,
                                       int64_t                     bill_id,
                                       int64_t                     page,
                                       int64_t                     page_size,
                                       csilk_json_t**              out_list,
                                       int64_t*                    out_total,
                                       recurring_usecase_result_t* out_res);

int recurring_usecase_list_pending(void*                       pool,
                                   int64_t                     user_id,
                                   int64_t                     ledger_id,
                                   csilk_json_t**              out_resp,
                                   recurring_usecase_result_t* out_res);

int recurring_usecase_confirm_occurrence(void*                              pool,
                                         const confirm_recurring_occ_cmd_t* cmd,
                                         csilk_json_t**                     out_resp,
                                         recurring_usecase_result_t*        out_res);

int recurring_usecase_skip_occurrence(void*                       pool,
                                      int64_t                     user_id,
                                      int64_t                     ledger_id,
                                      int64_t                     occ_id,
                                      csilk_json_t**              out_resp,
                                      recurring_usecase_result_t* out_res);

int recurring_usecase_run_daily_tick(void*       pool,
                                     const char* today_ymd,
                                     int*        out_created,
                                     int*        out_auto_posted,
                                     int*        out_failed,
                                     int*        out_shortfalls);

int recurring_usecase_build_calendar_outflows(void*          pool,
                                              int64_t        user_id,
                                              int64_t        ledger_id,
                                              const char*    start_ymd,
                                              const char*    end_ymd,
                                              int            horizon_days,
                                              csilk_json_t** out_events,
                                              char*          out_total_str,
                                              size_t         total_cap,
                                              csilk_json_t** out_shortfalls);
