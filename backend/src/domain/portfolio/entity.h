#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "core/financial/currency.h"
#include "core/financial/money.h"
#include "core/financial/percentage.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "domain/portfolio/fx_table.h"
#include "domain/portfolio/portfolio.h"

/**
 * @brief 单项投资标的持仓实体 (Portfolio Holding Item)
 * @note 严格禁止依赖任何外部 DB、传输协议或 JSON 框架
 */
typedef struct mf_holding_item {
    int64_t      asset_id;
    char         name[128];
    char         symbol[64];        /**< 标的代码 */
    char         asset_type[32];    /**< 标的类型: stock, fund, bond, crypto */
    char         cost_method[32];   /**< 成本法: weighted_average (默认) 或 fifo */
    currency_t   currency;
    quantity_t   quantity;          /**< 当前持仓份额 */
    price_t      net_value;         /**< 最新单位净值/市价 */
    price_t      prev_net_value;    /**< 上一交易日/净值日单位净值 */
    char         nav_date[16];      /**< 最新净值日期 YYYY-MM-DD */
    char         prev_nav_date[16]; /**< 上一净值日期 YYYY-MM-DD */
    bool         is_estimated;      /**< 是否盘中估算净值 */
    bool         nav_updated_today; /**< 最新净值是否已更新至今日 */
    bool         has_daily_pnl;     /**< 是否具备有效当日盈亏计算基线 */
    bool         is_opening_day;    /**< 是否存在首次建仓/期初持仓补录 */
    money_t      cost_basis;        /**< 账面累计总成本 */
    money_t      market_value;      /**< 当前市值 = quantity * net_value */
    money_t      prev_market_value; /**< 日初投入基准市值 = prev_mv + day_buy_cost */
    money_t      daily_pnl;         /**< 当日盈亏（含盘中交易调整） */
    double       daily_pnl_pct;     /**< 当日盈亏率 (百分比) */
    percentage_t daily_pnl_pct_dec; /**< 定点当日盈亏率 (百分比) */
    money_t      floating_pnl;      /**< 浮动盈亏 = market_value - cost_basis */
    double       floating_pct;      /**< 浮动盈亏率 (百分比) */
    money_t      realized_pnl;      /**< 历史累计已实现盈亏 */
} mf_holding_item_t;

/**
 * @brief 投资组合汇总实体 (Portfolio Summary)
 */
typedef struct mf_portfolio_summary {
    money_t total_market_value;
    money_t total_cost_basis;
    money_t total_floating_pnl;
    money_t total_realized_pnl;
    double  floating_pct;
    money_t total_daily_pnl;
    money_t total_prev_market_value;
    double  daily_pnl_pct;
    int     updated_today_count;
    int     estimated_today_count;
    int     active_holding_count;
    char    latest_nav_date[16];
} mf_portfolio_summary_t;

/**
 * @brief 用于持仓重放计算的时序交易事件事实 (Historical Trade Event Fact)
 */
typedef struct mf_portfolio_trade_event {
    int64_t    asset_id;
    char       type[32];    /**< buy, sell, income (分红派息) */
    char       tx_date[16]; /**< 交易日期 YYYY-MM-DD */
    quantity_t quantity;
    money_t    amount;
    price_t    price;
    money_t    fee;
    bool       is_opening; /**< 是否为历史期初持仓补录 */
} mf_portfolio_trade_event_t;

/**
 * @brief 用于历史每日盈亏重放的时序净值点 (Historical Price Point)
 */
typedef struct mf_portfolio_price_point {
    char    price_date[16]; /**< 净值/交易日期 YYYY-MM-DD */
    price_t price;          /**< 当日单位净值/不复权收盘价 */
    price_t prev_price; /**< 上一净值日净值（可为 0，重放引擎会按前序点补全） */
    bool is_estimated; /**< 是否盘中估值 */
} mf_portfolio_price_point_t;

/**
 * @brief 历史每日盈亏重放引擎输出的单日明细行
 */
typedef struct mf_portfolio_daily_pnl_row {
    char         pnl_date[16];
    quantity_t   quantity;
    price_t      prev_net_value;
    price_t      net_value;
    money_t      prev_market_value;
    money_t      market_value;
    money_t      daily_pnl;
    double       daily_pnl_pct;
    percentage_t daily_pnl_pct_dec;
    bool         is_estimated;
    bool         is_opening_day;
} mf_portfolio_daily_pnl_row_t;
