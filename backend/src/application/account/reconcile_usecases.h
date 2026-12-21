#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include <stddef.h>
#include <stdint.h>

/**
 * @file reconcile_usecases.h
 * @brief 账户余额对账（预览差异 + 原子生成校准分录）应用层用例
 */

#define MF_ACCOUNT_RECONCILE_MAX_ITEMS 200

int account_reconcile_usecase_preview(csilk_db_pool_t*               pool,
                                      int64_t             user_id,
                                      int64_t             ledger_id,
                                      int64_t             account_id,
                                      const csilk_json_t* body,
                                      csilk_json_t**      out_data,
                                      int*                out_code,
                                      char*               out_err,
                                      size_t              err_cap);

int account_reconcile_usecase_commit(csilk_db_pool_t*               pool,
                                     int64_t             user_id,
                                     int64_t             ledger_id,
                                     int64_t             account_id,
                                     const csilk_json_t* body,
                                     csilk_json_t**      out_data,
                                     int*                out_code,
                                     char*               out_err,
                                     size_t              err_cap);
