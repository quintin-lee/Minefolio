#pragma once

#include "core/ledger/ledger_engine.h"
#include "infrastructure/repositories/transaction_lot_repo_impl.h"
#include "common/db.h"
#include <stdbool.h>
#include <stdint.h>

/**
 * @file ledger_internal.h
 * @brief 账本引擎内部共享接口（供 engine / engine_ops / rebuild 互用）
 *
 * 这些函数不对外暴露；它们封装「资产所有者解析」「FIFO 判定」「lot 创建」
 * 「手续费子行回滚」「快照失效」等跨文件复用的账本原语。
 */

/**
 * @brief 校验调用方对资产的读/写权限，并解析规范所有者与成本法
 *
 * 所有者为资产 user_id；非所有者需通过共享账本角色授权。
 * require_write=true 时仅 owner/editor 角色可写。
 *
 * @param pool             数据库连接池
 * @param asset_id         资产 ID
 * @param caller_user_id   调用方用户 ID
 * @param require_write    是否要求写权限
 * @param out_owner_id     输出资产真实所有者 ID（可选）
 * @param out_is_fifo      输出是否 FIFO 成本法（可选）
 * @return 0 成功；<0 资产不存在、无权限或参数非法
 */
int ledger_internal_resolve_asset_owner(csilk_db_pool_t* pool,
                                        int64_t          asset_id,
                                        int64_t          caller_user_id,
                                        bool             require_write,
                                        int64_t*         out_owner_id,
                                        bool*            out_is_fifo);

/**
 * @brief 判断资产是否采用 FIFO 成本法（只读权限）
 *
 * 解析失败保守返回 false，退回加权平均成本法。
 *
 * @param pool     数据库连接池
 * @param user_id  调用方用户 ID
 * @param asset_id 资产 ID
 * @return true 表示 FIFO 成本法
 */
bool ledger_internal_asset_is_fifo(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id);

/**
 * @brief 计算含手续费的单位成本并插入未平仓的 FIFO 买入批次
 *
 * 单位成本 = (买入金额 + 手续费) / 份额，保留 8 位小数、ROUND_HALF_UP。
 *
 * @param pool     数据库连接池
 * @param user_id  资产所有者用户 ID
 * @param asset_id 资产 ID
 * @param tx_id    买入交易 ID
 * @param tx_date  交易业务日期
 * @param amount   买入金额
 * @param price    成交单价
 * @param qty      买入份额
 * @param fee      手续费
 * @return 新 lot 的 ID（>0）；<0 表示失败
 */
int64_t ledger_internal_create_buy_lot(csilk_db_pool_t* pool,
                                       int64_t          user_id,
                                       int64_t          asset_id,
                                       int64_t          tx_id,
                                       const char*      tx_date,
                                       money_t          amount,
                                       price_t          price,
                                       quantity_t       qty,
                                       money_t          fee);

void    ledger_internal_format_now_timestamp(char* buf, size_t cap);
money_t ledger_internal_compute_linked_delta(
    ledger_tx_type_t tx_type, const char* type_str, money_t amount, price_t price, quantity_t qty);
int ledger_internal_reverse_fee_children(csilk_db_pool_t* pool,
                                         int64_t          user_id,
                                         int64_t          tx_id,
                                         currency_t       cur,
                                         double           fx_rate_to_cny,
                                         const char*      tx_date);
int ledger_internal_invalidate_asset_snapshot_safe(csilk_db_pool_t* pool,
                                                   int64_t          user_id,
                                                   int64_t          asset_id,
                                                   const char*      event_date);
