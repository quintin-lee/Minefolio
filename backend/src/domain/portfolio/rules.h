#pragma once

#include <stddef.h>
#include "domain/portfolio/entity.h"

/**
 * @brief 纯领域计算：按时间序重放交易事件流，核算各持仓项的已实现盈亏、当前市值与浮动盈亏
 */
int mf_portfolio_rule_apply_trade_events(mf_holding_item_t*                items,
                                         size_t                            item_count,
                                         const mf_portfolio_trade_event_t* events,
                                         size_t                            event_count);

/**
 * @brief 纯领域计算：基于最新净值、上一净值日净值及当日成交流水计算各持仓的当日盈亏（128位定点）
 */
int mf_portfolio_rule_calc_daily_pnl(mf_holding_item_t*                items,
                                     size_t                            item_count,
                                     const mf_portfolio_trade_event_t* events,
                                     size_t                            event_count,
                                     const char*                       today_date);

/**
 * @brief 纯领域计算：汇总所有持仓项，产出投资组合全局 Summary（支持显式多币种折算）
 */
int mf_portfolio_rule_aggregate_summary(const mf_holding_item_t*  items,
                                        size_t                    item_count,
                                        currency_t                base_currency,
                                        const mf_fx_rate_table_t* fx_table,
                                        mf_portfolio_summary_t*   out_summary);
