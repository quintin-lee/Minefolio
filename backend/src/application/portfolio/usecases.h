#pragma once

#include "csilk/csilk.h"
#include "application/portfolio/commands.h"
#include "application/portfolio/dtos.h"
#include "core/financial/money.h"
#include "core/financial/currency.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include <stdbool.h>

/**
 * @brief 查询当前投资类资产持仓总市值与总成本（折算到基准币种后以高精度 money_t 累加）
 */
int portfolio_usecase_get_current_holdings_totals_m(void*      pool,
                                                    int64_t    user_id,
                                                    int64_t    ledger_id,
                                                    currency_t base_currency,
                                                    money_t*   out_cost,
                                                    money_t*   out_market);

/**
 * @brief 查询用户投资持仓报表及组合汇总（计算实时市值、浮动盈亏、浮动盈亏率与历史累计已实现盈亏）
 */
int portfolio_usecase_get_holdings(void*                        db_pool,
                                   const query_portfolio_cmd_t* cmd,
                                   csilk_json_t**               out_resp,
                                   portfolio_usecase_result_t*  out_res);

/**
 * @brief 查询用户交易表现与业绩报表 (Transaction Performance & PnL)
 */
int portfolio_usecase_get_performance(void*                        db_pool,
                                      const query_portfolio_cmd_t* cmd,
                                      csilk_json_t**               out_resp,
                                      portfolio_usecase_result_t*  out_res);

/**
 * @brief 查询用户仪表盘资产汇总 (Dashboard Net Worth, Category Breakdown, Recent Transactions)
 */
int portfolio_usecase_get_dashboard_summary(void*                        db_pool,
                                            const query_portfolio_cmd_t* cmd,
                                            csilk_json_t**               out_resp,
                                            portfolio_usecase_result_t*  out_res);

/**
 * @brief 计算并持久化单只资产在指定净值日的当日盈亏记录
 */
int portfolio_usecase_record_asset_daily_pnl(void*       pool,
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
int portfolio_usecase_get_daily_pnl_history(void*                        db_pool,
                                            const query_daily_pnl_cmd_t* cmd,
                                            csilk_json_t**               out_resp,
                                            portfolio_usecase_result_t*  out_res);
