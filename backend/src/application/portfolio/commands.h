#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "core/financial/rebalance.h"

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

/**
 * @brief 投资组合绩效与基准对比查询命令
 */
typedef struct query_portfolio_analytics_cmd {
    int64_t     user_id;
    int64_t     ledger_id;
    const char* period;           /**< "30d", "90d", "365d", "ytd", "all" */
    const char* benchmark_symbol; /**< 如 "sh000300", "^GSPC", 可为空或 "none" */
    const char* base_currency;    /**< 默认 CNY */
    const char* as_of_date;       /**< 可选 YYYY-MM-DD（测试用），NULL 表示今日 */
    double      risk_free_annual; /**< 年化无风险利率（小数，<=0 时默认 0.02） */
    bool        allow_backfill;   /**< 缺失指数历史时是否联网回补 */
} query_portfolio_analytics_cmd_t;

/**
 * @brief 资产配置偏离度与再平衡查询命令
 */
typedef struct query_portfolio_rebalance_cmd {
    int64_t     user_id;
    int64_t     ledger_id;
    const char* dimension;           /**< "asset_class" | "currency" | "market" */
    const char* base_currency;       /**< 默认 CNY */
    double      drift_threshold_pct; /**< 偏离阈值（%），默认 5.0 */
    double      additional_cash;     /**< 计划追加投入金额（基准货币） */
} query_portfolio_rebalance_cmd_t;

/**
 * @brief 保存目标资产配置权重命令
 */
typedef struct save_target_allocations_cmd {
    int64_t                             user_id;
    int64_t                             ledger_id;
    const char*                         dimension;
    const mf_target_allocation_entry_t* items;
    size_t                              item_count;
} save_target_allocations_cmd_t;
