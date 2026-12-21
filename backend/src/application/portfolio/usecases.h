#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include "application/portfolio/commands.h"
#include "application/portfolio/dtos.h"
#include "core/financial/money.h"
#include "core/financial/currency.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "domain/portfolio/entity.h"
#include <stdbool.h>

/**
 * @brief 查询当前投资类资产持仓总市值与总成本（折算到基准币种后以高精度 money_t 累加）
 */
int portfolio_usecase_get_current_holdings_totals_m(csilk_db_pool_t*      pool,
                                                    int64_t    user_id,
                                                    int64_t    ledger_id,
                                                    currency_t base_currency,
                                                    money_t*   out_cost,
                                                    money_t*   out_market);

/**
 * @brief 查询用户投资持仓报表及组合汇总（计算实时市值、浮动盈亏、浮动盈亏率与历史累计已实现盈亏）
 */
int portfolio_usecase_get_holdings(csilk_db_pool_t*                        db_pool,
                                   const query_portfolio_cmd_t* cmd,
                                   csilk_json_t**               out_resp,
                                   portfolio_usecase_result_t*  out_res);

/**
 * @brief 查询用户交易表现与业绩报表 (Transaction Performance & PnL)
 */
int portfolio_usecase_get_performance(csilk_db_pool_t*                        db_pool,
                                      const query_portfolio_cmd_t* cmd,
                                      csilk_json_t**               out_resp,
                                      portfolio_usecase_result_t*  out_res);

/**
 * @brief 查询用户仪表盘资产汇总 (Dashboard Net Worth, Category Breakdown, Recent Transactions)
 */
int portfolio_usecase_get_dashboard_summary(csilk_db_pool_t*                        db_pool,
                                            const query_portfolio_cmd_t* cmd,
                                            csilk_json_t**               out_resp,
                                            portfolio_usecase_result_t*  out_res);

/**
 * @brief 计算单只资产指定净值日的当日盈亏（含跨币种成交流水归一化及滞后净值回退）
 */
int portfolio_usecase_compute_asset_daily_pnl(csilk_db_pool_t*              pool,
                                              int64_t            user_id,
                                              mf_holding_item_t* io_item,
                                              const char*        today_date);

/**
 * @brief 计算并持久化单只资产在指定净值日的当日盈亏记录
 */
int portfolio_usecase_record_asset_daily_pnl(csilk_db_pool_t*       pool,
                                             int64_t     user_id,
                                             int64_t     ledger_id,
                                             int64_t     asset_id,
                                             const char* nav_date,
                                             quantity_t  qty,
                                             price_t     prev_nav,
                                             price_t     curr_nav,
                                             currency_t  asset_cur,
                                             bool        is_estimated);

/**
 * @brief 查询持仓每日盈亏历史记录（收益日历与每日柱状图）
 */
int portfolio_usecase_get_daily_pnl_history(csilk_db_pool_t*                        db_pool,
                                            const query_daily_pnl_cmd_t* cmd,
                                            csilk_json_t**               out_resp,
                                            portfolio_usecase_result_t*  out_res);

/**
 * @brief 从历史净值与交易流水事件溯源重算指定资产（自 from_date 起）的每日盈亏明细
 *
 * @param pool             数据库连接池
 * @param user_id          用户 ID
 * @param asset_id         资产 ID
 * @param from_date        起始重算日期 YYYY-MM-DD（NULL/空串表示全量重算）
 * @param out_days_written 输出写入天数（可为 NULL）
 * @return 0 成功；-1 失败
 */
int portfolio_usecase_rebuild_asset_daily_pnl(
    csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, const char* from_date, int* out_days_written);

/**
 * @brief 计算投资组合绩效曲线（TWRR、XIRR、最大回撤、波动率、夏普比率）及基准指数叠加对比
 */
int portfolio_usecase_get_analytics(csilk_db_pool_t*                                  pool,
                                    const query_portfolio_analytics_cmd_t* cmd,
                                    csilk_json_t**                         out_json,
                                    portfolio_usecase_result_t*            out_res);

/**
 * @brief 计算当前资产配置偏离度与再平衡调仓建议
 */
int portfolio_usecase_get_rebalance(csilk_db_pool_t*                                  pool,
                                    const query_portfolio_rebalance_cmd_t* cmd,
                                    csilk_json_t**                         out_json,
                                    portfolio_usecase_result_t*            out_res);

/**
 * @brief 保存或清空指定维度下的目标资产配置权重
 */
int portfolio_usecase_save_target_allocations(csilk_db_pool_t*                                pool,
                                              const save_target_allocations_cmd_t* cmd,
                                              csilk_json_t**                       out_json,
                                              portfolio_usecase_result_t*          out_res);
