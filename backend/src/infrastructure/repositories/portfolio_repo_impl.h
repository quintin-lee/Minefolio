#pragma once
#include "common/pool_fwd.h"

#include "domain/portfolio/repository.h"
#include "csilk/csilk.h"

/**
 * @brief 查询资产分类聚合市值与币种（排除负债）
 */
csilk_json_t* portfolio_repo_get_category_assets(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询负债类资产市值与币种
 */
csilk_json_t* portfolio_repo_get_liability_assets(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询最近 N 笔交易流水
 */
csilk_json_t*
portfolio_repo_get_recent_transactions(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int limit);

/**
 * @brief 查询用于 30 天趋势计算的资产基础数据
 */
csilk_json_t* portfolio_repo_get_trend_assets(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询用于 30 天趋势计算的余额变动记录
 */
csilk_json_t* portfolio_repo_get_trend_balance_logs(csilk_db_pool_t*       pool,
                                                    int64_t     user_id,
                                                    int64_t     ledger_id,
                                                    const char* start_date);

/**
 * @brief 查询交易表现中的全部关联交易
 */
csilk_json_t*
portfolio_repo_get_performance_transactions(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询投资类资产持仓原始成本与市值
 */
csilk_json_t* portfolio_repo_get_holdings_raw(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询持仓资产最近两条价格历史（rn=1 最新净值日，rn=2 前一净值日）
 */
csilk_json_t* portfolio_repo_get_latest_nav_pairs(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询指定资产在某日的交易事件数组（写入持仓每日盈亏用）
 */
csilk_json_t* portfolio_repo_get_asset_day_trades(csilk_db_pool_t*       pool,
                                                  int64_t     user_id,
                                                  int64_t     asset_id,
                                                  const char* tx_date);

/**
 * @brief 写入或更新某持仓标的在指定日期的每日盈亏记录（不降级已确认记录）
 */
int portfolio_repo_upsert_daily_pnl(csilk_db_pool_t*       pool,
                                    int64_t     user_id,
                                    int64_t     ledger_id,
                                    int64_t     asset_id,
                                    const char* pnl_date,
                                    const char* quantity_str,
                                    const char* prev_net_value_str,
                                    const char* net_value_str,
                                    const char* prev_market_value_str,
                                    const char* market_value_str,
                                    const char* daily_pnl_str,
                                    const char* daily_pnl_pct_str,
                                    const char* currency,
                                    const char* fx_rate_to_cny_str,
                                    const char* daily_pnl_cny_str,
                                    bool        is_estimated,
                                    bool        is_opening_day);

/**
 * @brief 查询 [start_date, end_date] 区间内持仓每日盈亏记录（按日期、资产升序）
 */
csilk_json_t* portfolio_repo_get_daily_pnl_history(csilk_db_pool_t*       pool,
                                                   int64_t     user_id,
                                                   int64_t     ledger_id,
                                                   int64_t     asset_id,
                                                   const char* start_date,
                                                   const char* end_date);

/**
 * @brief 查询指定资产全部历史交易事件（按交易日期、ID 升序，用于每日盈亏全量/增量重放）
 */
csilk_json_t* portfolio_repo_get_asset_all_trades(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id);
csilk_json_t* portfolio_repo_get_asset_all_trades_by_asset(csilk_db_pool_t* pool, int64_t asset_id);

/**
 * @brief 查询指定资产全部历史价格/净值序列（按日期升序）
 */
csilk_json_t* portfolio_repo_get_asset_price_series(csilk_db_pool_t* pool, int64_t asset_id);

/**
 * @brief 删除指定资产从 from_date 起（含）的持仓每日盈亏明细（from_date 为空时清空该资产全部）
 */
int portfolio_repo_delete_daily_pnl_from(csilk_db_pool_t*       pool,
                                         int64_t     user_id,
                                         int64_t     asset_id,
                                         const char* from_date);
int portfolio_repo_delete_daily_pnl_by_asset_from(csilk_db_pool_t* pool,
                                                  int64_t          asset_id,
                                                  const char*      from_date);

/**
 * @brief 查询用户（可选账本/单资产过滤）最新一条每日盈亏记录日期 YYYY-MM-DD
 */
int portfolio_repo_get_latest_daily_pnl_date(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t asset_id, char out_date[16]);

/**
 * @brief 统计指定资产已落库的每日盈亏天数
 */
int64_t portfolio_repo_count_asset_daily_pnl(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id);

/**
 * @brief 查询指定资产在 asset_price_history 中的最新净值日期 YYYY-MM-DD
 */
int portfolio_repo_get_asset_latest_price_date(csilk_db_pool_t* pool, int64_t asset_id, char out_date[16]);
