#pragma once

#include <stdint.h>

/**
 * @brief 持仓与组合报表查询命令
 */
typedef struct query_portfolio_cmd {
    int64_t     user_id;
    int64_t     ledger_id;
    const char* base_currency; /**< 基准货币代码，默认 CNY */
} query_portfolio_cmd_t;

/**
 * @brief 持仓每日盈亏明细/日历查询命令
 */
typedef struct query_daily_pnl_cmd {
    int64_t     user_id;
    int64_t     ledger_id;
    int64_t     asset_id;      /**< 0 表示全部持仓，>0 表示单只资产 */
    int         days;          /**< 默认 30，范围 1..365 */
    const char* month;         /**< 可选 YYYY-MM */
    const char* base_currency; /**< 基准货币代码，默认 CNY */
} query_daily_pnl_cmd_t;
