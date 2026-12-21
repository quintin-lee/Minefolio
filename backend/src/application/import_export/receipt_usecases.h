#pragma once
#include "common/pool_fwd.h"

/**
 * @file receipt_usecases.h
 * @brief 票据 AI OCR 识别应用层用例接口
 */

#include "csilk/csilk.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief 提交异步票据识别任务（若提交失败自动释放内部副本）
 * @return > 0 为任务 ID；<= 0 表示参数无效或提交失败
 */
int64_t receipt_usecase_scan_submit(csilk_db_pool_t*       pool,
                                    int64_t     user_id,
                                    const char* image_url,
                                    const char* model_override,
                                    const char* provider_override,
                                    bool*       out_deduplicated);

int64_t receipt_usecase_scan_submit_ledger(csilk_db_pool_t*       pool,
                                           int64_t     user_id,
                                           int64_t     ledger_id,
                                           const char* image_url,
                                           const char* model_override,
                                           const char* provider_override,
                                           bool*       out_deduplicated);

/**
 * @brief 同步执行结构化小票多模态 OCR 抽取与分类/规则匹配（供票据扫码与 IM 识图共享）
 */
int receipt_scan_extract_structured(csilk_db_pool_t*          pool,
                                    int64_t        user_id,
                                    int64_t        ledger_id,
                                    const char*    image_url,
                                    const char*    model_override,
                                    const char*    provider_override,
                                    csilk_json_t** out_receipt,
                                    char*          err_buf,
                                    size_t         err_cap);
