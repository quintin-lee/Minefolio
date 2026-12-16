#pragma once
#include "csilk/csilk.h"
#include "core/ledger/ledger_types.h"

/**
 * @file ledger_engine.h
 * @brief Minefolio 统一账本核心状态机与事件溯源引擎接口
 */

/* =========================================================================
 * 1. 纯数学计算算子（Pure Mathematical Functions - Zero Side Effects）
 * ========================================================================= */

/**
 * @brief 计算加仓/买入后的新持仓份额与加权成本基础
 *
 * 公式：
 * - new_quantity = prev_quantity + buy_quantity
 * - new_cost_basis = prev_cost_basis + buy_amount + buy_fee
 *
 * @param prev_qty   加仓前持仓份额
 * @param prev_cost  加仓前总成本
 * @param buy_qty    本次买入份额
 * @param buy_price  本次买入成交价
 * @param buy_fee    本次买入手续费
 * @param out_qty    输出加仓后总份额
 * @param out_cost   输出加仓后总成本
 * @return 0 成功；<0 错误
 */
int ledger_calc_buy_position(quantity_t  prev_qty,
                             money_t     prev_cost,
                             quantity_t  buy_qty,
                             price_t     buy_price,
                             money_t     buy_fee,
                             quantity_t* out_qty,
                             money_t*    out_cost);

/**
 * @brief 计算减仓/卖出后的新持仓份额、成本扣减额及已实现盈亏
 *
 * 公式：
 * - cost_reduction = (sell_qty / prev_qty) * prev_cost
 * - new_quantity = prev_qty - sell_qty
 * - new_cost_basis = prev_cost - cost_reduction
 * - realized_pnl = (sell_amount - sell_fee) - cost_reduction
 *
 * @param prev_qty            减仓前总份额
 * @param prev_cost           减仓前总成本
 * @param sell_qty            本次卖出份额
 * @param sell_price          本次卖出成交单价
 * @param sell_fee            本次卖出手续费
 * @param out_qty             输出减仓后剩余份额
 * @param out_cost            输出减仓后剩余成本
 * @param out_cost_reduction  输出扣减的持仓成本
 * @param out_realized_pnl    输出本次卖出实现的净盈亏额
 * @return 0 成功；<0 错误（如持仓不足）
 */
int ledger_calc_sell_position(quantity_t  prev_qty,
                              money_t     prev_cost,
                              quantity_t  sell_qty,
                              price_t     sell_price,
                              money_t     sell_fee,
                              quantity_t* out_qty,
                              money_t*    out_cost,
                              money_t*    out_cost_reduction,
                              money_t*    out_realized_pnl);

/**
 * @brief FIFO 先进先出法计算减仓/卖出后的新持仓份额、成本扣减额及已实现盈亏，并依次核销批次 (Lot Deduct)
 *
 * @param pool                数据库连接池
 * @param user_id             用户 ID
 * @param asset_id            资产 ID
 * @param sell_qty            本次卖出份额
 * @param sell_price          本次卖出成交单价
 * @param sell_fee            本次卖出手续费
 * @param out_qty             输出减仓后剩余总份额
 * @param out_cost            输出减仓后剩余总成本
 * @param out_cost_reduction  输出扣减的持仓成本
 * @param out_realized_pnl    输出本次卖出实现的净盈亏额
 * @return 0 成功；<0 错误（如持仓不足）
 */
int ledger_calc_sell_position_fifo(csilk_db_pool_t* pool,
                                   int64_t          user_id,
                                   int64_t          asset_id,
                                   quantity_t       sell_qty,
                                   price_t          sell_price,
                                   money_t          sell_fee,
                                   quantity_t*      out_qty,
                                   money_t*         out_cost,
                                   money_t*         out_cost_reduction,
                                   money_t*         out_realized_pnl);

/**
 * @brief 计算浮动盈亏 (Unrealized PnL = current_market_value - cost_basis)
 */
int ledger_calc_unrealized_pnl(quantity_t qty,
                               price_t    net_val,
                               money_t    cost_basis,
                               money_t*   out_unrealized_pnl);

/**
 * @brief 计算拆股/合股后的持仓份额、成本基础与除权单价（128 位定点数无损运算）
 *
 * - 拆股 (is_reverse=false)：new_qty = round(prev_qty * ratio, 8)，new_net = round(prev_net / ratio, 8)
 * - 合股 (is_reverse=true) ：new_qty = round(prev_qty / ratio, 8)，new_net = round(prev_net * ratio, 8)
 * - 两者总成本基础均保持不变：out_cost = prev_cost；要求 prev_qty > 0 且 ratio > 1。
 */
int ledger_calc_split_position(quantity_t  prev_qty,
                               money_t     prev_cost,
                               price_t     prev_net,
                               decimal_t   ratio,
                               bool        is_reverse,
                               quantity_t* out_qty,
                               money_t*    out_cost,
                               price_t*    out_net);

/**
 * @brief 计算送股/红股派发后的持仓份额、成本基础与除权单价
 *
 * - new_qty = prev_qty + bonus_qty；out_cost = prev_cost（摊薄单位成本）
 * - 若 prev_qty > 0 且 prev_net > 0，除权单价 new_net = round((prev_net * prev_qty) / new_qty, 8)
 */
int ledger_calc_stock_dividend_position(quantity_t  prev_qty,
                                        money_t     prev_cost,
                                        price_t     prev_net,
                                        quantity_t  bonus_qty,
                                        quantity_t* out_qty,
                                        money_t*    out_cost,
                                        price_t*    out_net);

/**
 * @brief 计算分红再投资 (DRIP) 后的持仓份额与成本基础
 *
 * - 若 drip_amount == 0 且 drip_price > 0，自动按 drip_price * drip_qty 推导
 * - new_qty = prev_qty + drip_qty；new_cost = prev_cost + drip_amount + drip_fee
 */
int ledger_calc_drip_position(quantity_t  prev_qty,
                              money_t     prev_cost,
                              quantity_t  drip_qty,
                              price_t     drip_price,
                              money_t     drip_amount,
                              money_t     drip_fee,
                              quantity_t* out_qty,
                              money_t*    out_cost);

/* =========================================================================
 * 2. 数据库事务操作算子 (Database Transaction Operators)
 * ========================================================================= */

#define LEDGER_ERR_FX_UNAVAILABLE (-3)

/**
 * @brief 应用交易事实到账本引擎（原子更新标的持仓/余额、资金账户、记录手续费子记录并生成审计日志）
 * 必须处于活跃的数据库事务中（BEGIN TRANSACTION ... COMMIT/ROLLBACK）。
 *
 * @param pool 数据库连接池
 * @param tx   交易事件描述符（若 tx->id == 0，将自动执行 INSERT 并填充 tx->id）
 * @return 0 成功；LEDGER_ERR_FX_UNAVAILABLE 缺少可用汇率；其它 < 0 失败
 */
int ledger_apply_tx(csilk_db_pool_t* pool, ledger_tx_t* tx);

/**
 * @brief 逆向回滚已生效的交易事实（回滚持仓、反转资金账户变动、回滚并清理所有关联手续费子项）
 * 必须处于活跃的数据库事务中。
 *
 * @param pool    数据库连接池
 * @param user_id 用户 ID
 * @param tx_id   待回滚的交易主键 ID
 * @return 0 成功；< 0 失败
 */
int ledger_reverse_tx(csilk_db_pool_t* pool, int64_t user_id, int64_t tx_id);

/**
 * @brief 记录日常收支记账事件并更新对应资产现金/负债余额
 */
int ledger_apply_expense(csilk_db_pool_t* pool,
                         int64_t          user_id,
                         int64_t          asset_id,
                         money_t          amount,
                         int              is_income,
                         int64_t          expense_id,
                         const char*      note);

/**
 * @brief 逆向回滚日常收支记账事件
 */
int ledger_reverse_expense(csilk_db_pool_t* pool,
                           int64_t          user_id,
                           int64_t          asset_id,
                           money_t          amount,
                           int              is_income,
                           int64_t          expense_id,
                           const char*      note);

/**
 * @brief 记录资产间调拨转账事件并原子更新双方账户余额
 */
int ledger_apply_transfer(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          int64_t          from_asset_id,
                          int64_t          to_asset_id,
                          money_t          amount,
                          int64_t          transfer_id,
                          const char*      note);

/**
 * @brief 按指定业务日期逆向回滚资产间调拨转账事件，并使双方历史快照失效
 */
int ledger_reverse_transfer_dated(csilk_db_pool_t* pool,
                                  int64_t          user_id,
                                  int64_t          from_asset_id,
                                  int64_t          to_asset_id,
                                  money_t          amount,
                                  int64_t          transfer_id,
                                  const char*      note,
                                  const char*      transfer_date);

/**
 * @brief 逆向回滚资产间调拨转账事件
 */
int ledger_reverse_transfer(csilk_db_pool_t* pool,
                            int64_t          user_id,
                            int64_t          from_asset_id,
                            int64_t          to_asset_id,
                            money_t          amount,
                            int64_t          transfer_id,
                            const char*      note);

/**
 * @brief 按指定业务日期应用日常收支事件并自动失效该日起的检查点快照
 */
int ledger_apply_expense_dated(csilk_db_pool_t* pool,
                               int64_t          user_id,
                               int64_t          asset_id,
                               money_t          amount,
                               int              is_income,
                               int64_t          expense_id,
                               const char*      note,
                               const char*      expense_date);

/**
 * @brief 按指定业务日期回滚日常收支事件并自动失效该日起的检查点快照
 */
int ledger_reverse_expense_dated(csilk_db_pool_t* pool,
                                 int64_t          user_id,
                                 int64_t          asset_id,
                                 money_t          amount,
                                 int              is_income,
                                 int64_t          expense_id,
                                 const char*      note,
                                 const char*      expense_date);

/**
 * @brief 按指定业务日期应用划转事件并自动失效双方资产该日起的检查点快照
 */
int ledger_apply_transfer_dated(csilk_db_pool_t* pool,
                                int64_t          user_id,
                                int64_t          from_asset_id,
                                int64_t          to_asset_id,
                                money_t          amount,
                                int64_t          transfer_id,
                                const char*      note,
                                const char*      transfer_date);

/* =========================================================================
 * 3. 状态重算与事件溯源重建 (State Rebuild / Event Sourcing Engine)
 * ========================================================================= */

/**
 * @brief 按时间戳顺序重放指定投资资产的交易（支持排除指定交易），重新推导并物化其持仓份额、加权成本基础与市值
 *
 * @param pool           数据库连接池
 * @param user_id        用户 ID
 * @param asset_id       目标投资资产 ID
 * @param out_state      输出重算后的最终持仓状态（可选，可传 NULL）
 * @param exclude_tx_id  重放时跳过的交易 ID（若 <= 0 则重放所有交易）
 * @return 0 成功；< 0 失败
 */
int ledger_rebuild_position_ex(csilk_db_pool_t*         pool,
                               int64_t                  user_id,
                               int64_t                  asset_id,
                               ledger_position_state_t* out_state,
                               int64_t                  exclude_tx_id);

/**
 * @brief 按时间戳顺序重放指定投资资产的交易（优先从最新检查点快照增量重放），重新推导并物化其持仓份额、加权成本基础与市值
 *
 * @param pool      数据库连接池
 * @param user_id   用户 ID
 * @param asset_id  目标投资资产 ID
 * @param out_state 输出重算后的最终持仓状态（可选，可传 NULL）
 * @return 0 成功；< 0 失败
 */
int ledger_rebuild_position(csilk_db_pool_t*         pool,
                            int64_t                  user_id,
                            int64_t                  asset_id,
                            ledger_position_state_t* out_state);

/**
 * @brief 从零按时间戳顺序重放指定资金/负债账户的所有交易、收支及转账，重新推导并物化其当前现金/负债余额
 *
 * @param pool      数据库连接池
 * @param user_id   用户 ID
 * @param asset_id  目标资金资产 ID
 * @param out_state 输出重算后的最终账户状态（可选，可传 NULL）
 * @return 0 成功；< 0 失败
 */
int ledger_rebuild_account(csilk_db_pool_t*        pool,
                           int64_t                 user_id,
                           int64_t                 asset_id,
                           ledger_account_state_t* out_state);

/**
 * @brief 全局重算用户的所有资产账户与投资标的状态（保证：original state == rebuild state）
 *
 * @param pool    数据库连接池
 * @param user_id 用户 ID
 * @return 0 成功；< 0 失败
 */
int ledger_rebuild_portfolio(csilk_db_pool_t* pool, int64_t user_id);
int ledger_rebuild_portfolio_in_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 向 common/balance 注册账本核算、持仓重建及汇率查询回调钩子
 *
 * 必须在服务启动或调用跨币种/卖出/回滚路径前执行。
 */
void ledger_register_balance_hooks(void);
