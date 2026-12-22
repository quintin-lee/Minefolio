/**
 * @file entity.h
 * @brief 转账领域实体定义 (Domain Transfer Entity)
 */

#pragma once

#include <stdint.h>

/**
 * @brief 转账记录实体
 */
typedef struct {
    int64_t id;                /**< 主键 ID */
    int64_t user_id;           /**< 用户 ID */
    int64_t from_asset_id;     /**< 转出资产 ID */
    int64_t to_asset_id;       /**< 转入资产 ID */
    double  amount;            /**< 划转金额 */
    char    amount_str[64];    /**< 划转金额十进制字符串 */
    char    currency[8];       /**< 货币代码 */
    char    transfer_date[24]; /**< 转账时间 (YYYY-MM-DD 或 YYYY-MM-DD HH:MM:SS) */
    char    note[256];         /**< 备注 */
    int64_t ledger_id;         /**< 账本 ID */
    int64_t from_tx_id;        /**< 关联 transfer_out 交易 ID */
    int64_t to_tx_id;          /**< 关联 transfer_in 交易 ID */
    char    idempotency_key[128]; /**< 客户端幂等键 (离线同步去重) */
    char    created_at[32];    /**< 创建时间 */
} mf_transfer_t;
