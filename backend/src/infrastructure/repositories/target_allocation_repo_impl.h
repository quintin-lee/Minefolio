#pragma once
#include "common/pool_fwd.h"

#include "core/financial/rebalance.h"
#include "csilk/csilk.h"

#include <stddef.h>
#include <stdint.h>

/**
 * @brief 查询指定用户在指定账本与维度下的目标资产配置列表
 * @return csilk_json_t* JSON 数组，每项含 bucket_key, target_weight
 */
csilk_json_t* mf_target_allocation_repo_list(csilk_db_pool_t*       pool,
                                             int64_t     user_id,
                                             int64_t     ledger_id,
                                             const char* dimension);

/**
 * @brief 原子替换指定用户在指定账本与维度下的全套目标资产配置权重
 */
int mf_target_allocation_repo_replace(csilk_db_pool_t*                               pool,
                                      int64_t                             user_id,
                                      int64_t                             ledger_id,
                                      const char*                         dimension,
                                      const mf_target_allocation_entry_t* items,
                                      size_t                              count);

/**
 * @brief 查询用于资产配置统计与再平衡的非负债正市值资产明细
 */
csilk_json_t*
mf_target_allocation_repo_get_assets(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);
