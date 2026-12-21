#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include <stddef.h>
#include <stdint.h>

/**
 * @file bill_import_usecases.h
 * @brief 结构化账单导入（预览去重 + 幂等落库）应用层用例
 */

#define MF_BILL_IMPORT_MAX_ROWS 2000

/**
 * @brief 预览结构化账单行、匹配智能规则与资产/分类，并检测库内与批次内重复
 */
int bill_import_usecase_preview(csilk_db_pool_t*               pool,
                                int64_t             user_id,
                                int64_t             ledger_id,
                                const csilk_json_t* body,
                                csilk_json_t**      out_data,
                                int*                out_code,
                                char*               out_err,
                                size_t              err_cap);

/**
 * @brief 幂等提交结构化账单行到账本核心或日常收支表
 */
int bill_import_usecase_commit(csilk_db_pool_t*               pool,
                               int64_t             user_id,
                               int64_t             ledger_id,
                               const csilk_json_t* body,
                               csilk_json_t**      out_data,
                               int*                out_code,
                               char*               out_err,
                               size_t              err_cap);
