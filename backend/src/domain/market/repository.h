#pragma once
#include "common/pool_fwd.h"

#include <stdint.h>
#include <stddef.h>
#include "domain/market/entity.h"

/**
 * @brief 市场行情与汇率仓储抽象契约接口 (Domain Market Repository Contract)
 * @note 纯 C 契约，严格禁止依赖 HTTP 框架或直接编写 SQL
 */

/**
 * @brief 更新或保存外币对 CNY 汇率（十进制字符串入口）
 */
int mf_market_repo_save_exchange_rate_str(csilk_db_pool_t* pool, const char* currency, const char* rate_str);

/**
 * @brief 更新或保存外币对 CNY 汇率
 */
int mf_market_repo_save_exchange_rate(csilk_db_pool_t* pool, const char* currency, double rate);

/**
 * @brief 记录资产最新价格历史快照 (K 线)
 */
int mf_market_repo_record_price_history(
    csilk_db_pool_t* pool, int64_t asset_id, const char* date, price_t price, currency_t cur);

/**
 * @brief 记录资产价格历史快照（含前收盘价、估算标记与来源，不降级已确认净值）
 */
int mf_market_repo_record_price_history_ex(csilk_db_pool_t*       pool,
                                           int64_t     asset_id,
                                           const char* date,
                                           price_t     price,
                                           price_t     prev_price,
                                           currency_t  cur,
                                           bool        is_estimated,
                                           const char* price_source);

/**
 * @brief 仅当指定日期尚无记录时补全价格历史（用于补齐基金 jzrq 上一确认净值）
 */
int mf_market_repo_record_price_history_if_missing(csilk_db_pool_t*       pool,
                                                   int64_t     asset_id,
                                                   const char* date,
                                                   price_t     price,
                                                   currency_t  cur,
                                                   const char* price_source);

/**
 * @brief 强制校正模式写入价格历史：以行情源数据覆盖，但保留人工录入(price_source='manual')记录
 */
int mf_market_repo_correct_price_history(csilk_db_pool_t*       pool,
                                         int64_t     asset_id,
                                         const char* date,
                                         price_t     price,
                                         price_t     prev_price,
                                         currency_t  cur,
                                         const char* price_source);

/**
 * @brief 删除指定日期的自动来源价格历史记录（保留 initial/manual/未知来源）
 */
int mf_market_repo_delete_price_history_at(csilk_db_pool_t*       pool,
                                           int64_t     user_id,
                                           int64_t     asset_id,
                                           const char* date);

/**
 * @brief 更新指定日期记录的前收价（校正人工记录后的 daily_pnl 基准）
 */
int mf_market_repo_update_price_history_prev(csilk_db_pool_t*       pool,
                                             int64_t     user_id,
                                             int64_t     asset_id,
                                             const char* date,
                                             price_t     prev_price);

/**
 * @brief 获取严格早于 before_date 的最近一条有效净值记录
 */
int mf_market_repo_get_prev_price(csilk_db_pool_t*       pool,
                                  int64_t     asset_id,
                                  const char* before_date,
                                  price_t*    out_price,
                                  char*       out_date,
                                  size_t      date_cap);

/**
 * @brief 获取指定日期记录中已保存的 prev_price（供同日手工修订净值时保留前收基准）
 */
int mf_market_repo_get_day_prev_price(csilk_db_pool_t*       pool,
                                      int64_t     asset_id,
                                      const char* price_date,
                                      price_t*    out_price);

/**
 * @brief 更新资产的最新市场行情净值/价格
 */
int mf_market_repo_update_asset_quote(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, price_t price);

/* ── Market Source Preferences ── */

int mf_market_repo_list_source_prefs(csilk_db_pool_t*                   pool,
                                     int64_t                 user_id,
                                     mf_market_source_pref_t* out_prefs,
                                     int                     max_prefs);

int mf_market_repo_upsert_source_pref(csilk_db_pool_t*                         pool,
                                      const mf_market_source_pref_t* pref);

int mf_market_repo_delete_source_pref(csilk_db_pool_t* pool, int64_t user_id, int64_t pref_id);

/* ── Market Source Health ── */

int mf_market_repo_record_health(csilk_db_pool_t* pool,
                                 const char* driver_name,
                                 const char* stat_date,
                                 int         total_delta,
                                 int         success_delta,
                                 int         latency_ms,
                                 const char* error_msg);

int mf_market_repo_list_health(csilk_db_pool_t*                     pool,
                               const char*               driver_name,
                               const char*               start_date,
                               const char*               end_date,
                               mf_market_source_health_t* out_rows,
                               int                        max_rows);
