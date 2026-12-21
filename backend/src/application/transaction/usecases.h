#pragma once
#include "common/pool_fwd.h"

#include "application/transaction/commands.h"
#include "application/transaction/dtos.h"

/**
 * @brief 创建交易用例 (Create Transaction Use Case)
 */
int tx_usecase_create(csilk_db_pool_t* pool, const create_tx_cmd_t* cmd, tx_usecase_result_t* out_res);

/**
 * @brief 更新交易用例 (Update Transaction Use Case)
 */
int tx_usecase_update(csilk_db_pool_t* pool, const update_tx_cmd_t* cmd, tx_usecase_result_t* out_res);

/**
 * @brief 删除交易用例 (Delete Transaction Use Case)
 */
int tx_usecase_delete(csilk_db_pool_t* pool, const delete_tx_cmd_t* cmd, tx_usecase_result_t* out_res);

/**
 * @brief 分页查询交易列表用例 (Query Transactions Use Case)
 */
int tx_usecase_query(csilk_db_pool_t* pool, const query_tx_filter_t* filter, tx_usecase_result_t* out_res);

/**
 * @brief 按月份汇总统计交易金额用例 (Monthly Transaction Summary Use Case)
 */
int tx_usecase_monthly(csilk_db_pool_t*                pool,
                       int64_t              user_id,
                       int64_t              ledger_id,
                       const char*          month,
                       tx_usecase_result_t* out_res);
