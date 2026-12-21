#pragma once
#include "common/pool_fwd.h"

#include "domain/market/repository.h"
#include "csilk/csilk.h"

/* 基础设施层：基于 SQL/SQLite 实现市场行情及汇率仓储契约 */

/**
 * @brief 查询指定资产的历史价格走势记录列表
 */
csilk_json_t*
mf_market_repo_price_history_list(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, int limit);

/**
 * @brief 查询指定资产在 [start_date, end_date] 区间内的完整价格序列（升序）
 * @return csilk_json_t* JSON 数组，每项含 price_date / price / prev_price / price_source / currency
 */
csilk_json_t* mf_market_repo_price_history_range(
    csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, const char* start_date, const char* end_date);

/**
 * @brief 从数据库查询大盘指数记录列表 (只读)
 * @param pool 数据库连接池
 * @param category 分类过滤 ("all" 或 NULL 表示全量)
 * @return csilk_json_t* JSON 数组
 */
csilk_json_t* mf_market_repo_get_indices(csilk_db_pool_t* pool, const char* category);

/**
 * @brief Upsert 写入或更新单条大盘指数记录到数据库
 */
int mf_market_repo_upsert_index(csilk_db_pool_t*       pool,
                                const char* symbol,
                                const char* name,
                                const char* category,
                                const char* region_flag,
                                double      current_price,
                                double      change_amount,
                                double      change_percent,
                                double      prev_close,
                                double      open_price,
                                double      high_price,
                                double      low_price,
                                const char* currency,
                                const char* quote_time,
                                const char* sparkline_json);

/**
 * @brief Upsert 写入或更新大盘指数日线历史收盘记录
 */
int mf_market_repo_upsert_index_history(csilk_db_pool_t*       pool,
                                        const char* symbol,
                                        const char* price_date,
                                        double      close_price,
                                        double      prev_close,
                                        const char* currency);

/**
 * @brief 查询指定大盘指数在 [start_date, end_date] 区间内的历史收盘记录（日期升序）
 * @return csilk_json_t* JSON 数组，每项含 price_date / close_price / prev_close / currency
 */
csilk_json_t* mf_market_repo_get_index_history(csilk_db_pool_t*       pool,
                                               const char* symbol,
                                               const char* start_date,
                                               const char* end_date);

/**
 * @brief 从数据库直接查询所有基础货币为 CNY 的实时外汇汇率映射
 * @return csilk_json_t* JSON 对象，形如 {"CNY": 1.0, "USD": 6.6881, ...}
 */
csilk_json_t* mf_market_repo_get_all_exchange_rates(csilk_db_pool_t* pool);
