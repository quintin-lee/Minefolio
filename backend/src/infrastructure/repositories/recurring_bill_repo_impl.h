#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include "domain/recurring/repository.h"

/**
 * @file recurring_bill_repo_impl.h
 * @brief 周期账单与期次基础设施仓储实现声明（SQLite / PostgreSQL 双方言通用）
 */

csilk_json_t* recurring_repo_list_paged(csilk_db_pool_t*       pool,
                                        int64_t     user_id,
                                        int64_t     ledger_id,
                                        const char* bill_type,
                                        const char* status,
                                        int64_t     page,
                                        int64_t     page_size,
                                        int64_t*    out_total);

csilk_json_t* recurring_repo_get_detailed(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id);

csilk_json_t* recurring_repo_list_occurrences_paged(csilk_db_pool_t*   pool,
                                                    int64_t user_id,
                                                    int64_t ledger_id,
                                                    int64_t bill_id,
                                                    int64_t page,
                                                    int64_t page_size,
                                                    int64_t* out_total);

csilk_json_t* recurring_repo_list_pending_detailed(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询资产当前余额（用于信用卡建议还款额与 7 天余额缺口核查；返回 masked 标志）
 */
int recurring_repo_get_asset_balance_info(csilk_db_pool_t*   pool,
                                          int64_t user_id,
                                          int64_t asset_id,
                                          char*   out_balance_str,
                                          size_t  bal_cap,
                                          char*   out_currency,
                                          size_t  cur_cap,
                                          char*   out_asset_type,
                                          size_t  type_cap,
                                          char*   out_name,
                                          size_t  name_cap,
                                          bool*   out_is_masked,
                                          bool*   out_is_archived);
