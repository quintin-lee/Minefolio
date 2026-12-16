#pragma once

#include "application/asset/usecases.h"
#include "common/db.h"
#include <stdint.h>

/**
 * @brief 解析资产关联的账户 ID（内部辅助，跨 asset usecase 子文件复用）
 */
int64_t asset_internal_resolve_account_id(csilk_db_pool_t* pool,
                                          int64_t          user_id,
                                          int64_t          ledger_id,
                                          int64_t          account_id);
