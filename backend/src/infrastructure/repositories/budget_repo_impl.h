/**
 * @file budget_repo_impl.h
 * @brief 持久化月度预算仓储接口
 */
#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 查询账本下全部预算配置（category_id = 0 表示月度总预算）
 */
csilk_json_t* mf_budget_repo_list(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 按 (user_id, ledger_id, category_id) 查询单条预算
 */
csilk_json_t*
mf_budget_repo_get(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t category_id);

/**
 * @brief 按 ID 查询单条预算（含 category_name）
 */
csilk_json_t* mf_budget_repo_get_by_id(csilk_db_pool_t* pool, int64_t user_id, int64_t id);

/**
 * @brief 创建或更新月度预算上限（ADR-006 十进制字符串边界契约）
 */
int mf_budget_repo_upsert_str(csilk_db_pool_t*       pool,
                              int64_t     user_id,
                              int64_t     ledger_id,
                              int64_t     category_id,
                              const char* monthly_limit_str,
                              const char* alert_threshold_pct_str,
                              const char* note,
                              int64_t*    out_id);

/**
 * @brief 创建或更新月度预算上限（double 兼容封装）
 */
int mf_budget_repo_upsert(csilk_db_pool_t*       pool,
                          int64_t     user_id,
                          int64_t     ledger_id,
                          int64_t     category_id,
                          double      monthly_limit,
                          double      alert_threshold_pct,
                          const char* note,
                          int64_t*    out_id);

/**
 * @brief 按 ID 删除预算
 */
int mf_budget_repo_delete_by_id(csilk_db_pool_t* pool, int64_t user_id, int64_t id);

/**
 * @brief 按 (user_id, ledger_id, category_id) 删除预算
 */
int mf_budget_repo_delete(csilk_db_pool_t*    pool,
                          int64_t  user_id,
                          int64_t  ledger_id,
                          int64_t  category_id,
                          int64_t* out_deleted_id);

#ifdef __cplusplus
}
#endif
