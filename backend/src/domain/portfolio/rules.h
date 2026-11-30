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
 * @brief 纯领域计算：双指针按日重放历史净值序列与交易事件流，产出精确历史每日盈亏序列
 *        （完整覆盖加仓、减仓、现金分红、当日清仓及未记录早年建仓的期初份额）
 *
 * @param asset_id      标的 ID
 * @param asset_cur     标的币种
 * @param opening_qty   事件流起点之前的期初份额（无缺失历史交易时为 0）
 * @param events        按 tx_date ASC 排列的交易事件数组
 * @param event_count   交易事件数量
 * @param prices        按 price_date ASC 排列的历史净值点数组
 * @param price_count   历史净值点数量
 * @param from_date     可选输出起始日期（含，NULL/空串表示从第一条起）
 * @param to_date       可选输出截止日期（含，NULL/空串表示到最后一条止）
 * @param out_rows      输出堆分配结果数组（调用方 free）
 * @param out_count     输出数组长度
 * @return 0 成功；-1 参数或内存错误
 */
int mf_portfolio_rule_replay_daily_pnl(int64_t                           asset_id,
                                       currency_t                        asset_cur,
                                       quantity_t                        opening_qty,
                                       const mf_portfolio_trade_event_t* events,
                                       size_t                            event_count,
                                       const mf_portfolio_price_point_t* prices,
                                       size_t                            price_count,
                                       const char*                       from_date,
                                       const char*                       to_date,
                                       mf_portfolio_daily_pnl_row_t**    out_rows,
                                       size_t*                           out_count);

/**
 * @brief 纯领域计算：汇总所有持仓项，产出投资组合全局 Summary（支持显式多币种折算）
 */
int mf_portfolio_rule_aggregate_summary(const mf_holding_item_t*  items,
                                        size_t                    item_count,
                                        currency_t                base_currency,
                                        const mf_fx_rate_table_t* fx_table,
                                        mf_portfolio_summary_t*   out_summary);
