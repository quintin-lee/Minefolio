/**
 * @file repository.h
 * @brief AI 域仓储契约接口 (Domain AI Repository Interface)
 *
 * 为 AI tools 和 workflows 提供统一的数据访问接口，
 * 隔离对 legacy repository 的直接依赖。
 */

#pragma once
#include "common/pool_fwd.h"

#include "csilk/csilk.h"
#include <stdbool.h>
#include <stdint.h>

/**
 * @brief 获取用户资产列表
 */
csilk_json_t* mf_ai_repo_asset_list(
    csilk_db_pool_t* pool, int64_t user_id, int64_t page, int64_t page_size, const char* type, int64_t* total);
csilk_json_t* mf_ai_repo_asset_list_ledger(csilk_db_pool_t*       pool,
                                           int64_t     user_id,
                                           int64_t     ledger_id,
                                           int64_t     page,
                                           int64_t     page_size,
                                           const char* type,
                                           int64_t*    total);

/**
 * @brief 获取单个资产详情
 */
csilk_json_t* mf_ai_repo_asset_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id);
csilk_json_t*
mf_ai_repo_asset_get_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t id);

/**
 * @brief 获取资产价格历史
 */
csilk_json_t*
mf_ai_repo_price_history_list(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, int64_t limit);

/**
 * @brief 获取用户日常收支列表
 */
csilk_json_t* mf_ai_repo_daily_expense_list(csilk_db_pool_t*       pool,
                                            int64_t     user_id,
                                            int64_t     page,
                                            int64_t     page_size,
                                            const char* date_from,
                                            const char* date_to,
                                            int64_t     category_id,
                                            const char* expense_type,
                                            int64_t*    total);
csilk_json_t* mf_ai_repo_daily_expense_list_ledger(csilk_db_pool_t*       pool,
                                                   int64_t     user_id,
                                                   int64_t     ledger_id,
                                                   int64_t     page,
                                                   int64_t     page_size,
                                                   const char* date_from,
                                                   const char* date_to,
                                                   int64_t     category_id,
                                                   const char* expense_type,
                                                   int64_t*    total);

/**
 * @brief 插入日常收支记录
 */
int64_t mf_ai_repo_daily_expense_insert(csilk_db_pool_t*       pool,
                                        int64_t     user_id,
                                        int64_t     ledger_id,
                                        const char* expense_date,
                                        const char* expense_type,
                                        double      amount,
                                        const char* currency,
                                        int64_t     category_id,
                                        int64_t     asset_id,
                                        const char* note);

/**
 * @brief 获取用户分类列表
 */
csilk_json_t* mf_ai_repo_category_list(csilk_db_pool_t* pool, int64_t user_id, const char* type);

/**
 * @brief 获取用户交易列表
 */
csilk_json_t* mf_ai_repo_transaction_list(
    csilk_db_pool_t* pool, int64_t user_id, int64_t page, int64_t page_size, const char* type, int64_t* total);
csilk_json_t* mf_ai_repo_transaction_list_ledger(csilk_db_pool_t*       pool,
                                                 int64_t     user_id,
                                                 int64_t     ledger_id,
                                                 int64_t     page,
                                                 int64_t     page_size,
                                                 const char* type,
                                                 int64_t*    total);

/**
 * @brief 插入转账记录
 */
int64_t mf_ai_repo_transfer_insert(csilk_db_pool_t*       pool,
                                   int64_t     user_id,
                                   int64_t     from_asset_id,
                                   int64_t     to_asset_id,
                                   double      amount,
                                   const char* currency,
                                   const char* transfer_date,
                                   const char* note);

/**
 * @brief 获取日常收支按分类月度汇总
 */
csilk_json_t*
mf_ai_repo_daily_expense_monthly_by_category(csilk_db_pool_t* pool, int64_t user_id, const char* pattern);
csilk_json_t* mf_ai_repo_daily_expense_monthly_by_category_ledger(csilk_db_pool_t*       pool,
                                                                  int64_t     user_id,
                                                                  int64_t     ledger_id,
                                                                  const char* pattern);

/**
 * @brief 获取日常收支按分类历史月均消费（排除指定月份模式，RBAC 过滤未脱敏资产）
 */
csilk_json_t* mf_ai_repo_daily_expense_hist_avg_by_category(csilk_db_pool_t*       pool,
                                                            int64_t     user_id,
                                                            const char* exclude_month_pattern);
csilk_json_t* mf_ai_repo_daily_expense_hist_avg_by_category_ledger(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* exclude_month_pattern);

/**
 * @brief 查询用户储蓄/预算目标列表
 */
csilk_json_t* mf_ai_repo_savings_goals_list(csilk_db_pool_t* pool, int64_t user_id);

/**
 * @brief 创建或更新用户储蓄/预算目标（goal_id > 0 为更新，否则新建）
 */
int mf_ai_repo_savings_goal_upsert(csilk_db_pool_t*       pool,
                                   int64_t     user_id,
                                   int64_t     goal_id,
                                   const char* name,
                                   double      target_amount,
                                   double      current_amount,
                                   const char* deadline,
                                   const char* note,
                                   int64_t*    out_id);

/**
 * @brief 获取日常收支月度总额
 */
csilk_json_t*
mf_ai_repo_daily_expense_monthly_totals(csilk_db_pool_t* pool, int64_t user_id, const char* pattern);
csilk_json_t* mf_ai_repo_daily_expense_monthly_totals_ledger(csilk_db_pool_t*       pool,
                                                               int64_t     user_id,
                                                               int64_t     ledger_id,
                                                               const char* pattern);

/**
 * @brief 获取交易月度汇总
 */
csilk_json_t* mf_ai_repo_transaction_monthly(csilk_db_pool_t* pool, int64_t user_id, const char* pattern);
csilk_json_t* mf_ai_repo_transaction_monthly_ledger(csilk_db_pool_t*       pool,
                                                    int64_t     user_id,
                                                    int64_t     ledger_id,
                                                    const char* pattern);

/**
 * @brief 按 ID 查询单个储蓄/预算目标（校验 user_id 归属）
 */
csilk_json_t* mf_ai_repo_savings_goal_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id);

/**
 * @brief 按 ID 删除储蓄/预算目标（校验 user_id 归属）
 */
int mf_ai_repo_savings_goal_delete(csilk_db_pool_t* pool, int64_t user_id, int64_t id);

/**
 * @brief 按 ID 查询单笔日常收支完整详情（含分类名、账户名，供更新/删除 Diff 预览）
 */
csilk_json_t* mf_ai_repo_daily_expense_get(csilk_db_pool_t* pool, int64_t user_id, int64_t id);

/**
 * @brief 标记指定用户消息中的草稿操作为已执行 (executed)
 */
int mf_ai_repo_mark_draft_executed(csilk_db_pool_t* pool, int64_t user_id, const char* draft_token);

/**
 * @brief 查询用户日常消费的月均支出总额（按月聚合均值，RBAC 过滤未脱敏资产）
 */
double mf_ai_repo_avg_monthly_burn(csilk_db_pool_t* pool, int64_t user_id);
double mf_ai_repo_avg_monthly_burn_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询用户日常收入的月均总额（positive_only 为真时仅统计 amount > 0 的记录）
 */
double mf_ai_repo_avg_monthly_income(csilk_db_pool_t* pool, int64_t user_id, bool positive_only);
double mf_ai_repo_avg_monthly_income_ledger(csilk_db_pool_t*   pool,
                                            int64_t user_id,
                                            int64_t ledger_id,
                                            bool    positive_only);

/**
 * @brief 查询指定日期起的近期日常消费流水（含分类名，RBAC 过滤）
 */
csilk_json_t*
mf_ai_repo_expenses_since(csilk_db_pool_t* pool, int64_t user_id, const char* since_date, int limit);
csilk_json_t* mf_ai_repo_expenses_since_ledger(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* since_date, int limit);

/**
 * @brief 查询指定日期起按分类聚合的消费统计（次数、均值、平方均值）
 */
csilk_json_t*
mf_ai_repo_expense_category_stats_since(csilk_db_pool_t* pool, int64_t user_id, const char* since_date);
csilk_json_t* mf_ai_repo_expense_category_stats_since_ledger(csilk_db_pool_t*       pool,
                                                             int64_t     user_id,
                                                             int64_t     ledger_id,
                                                             const char* since_date);

/**
 * @brief 查询指定日期起的近期投资/账户交易流水（RBAC 过滤）
 */
csilk_json_t*
mf_ai_repo_transactions_since(csilk_db_pool_t* pool, int64_t user_id, const char* since_date, int limit);
csilk_json_t* mf_ai_repo_transactions_since_ledger(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* since_date, int limit);

/**
 * @brief 查询用户处于 active 状态的周期性现金流排期（双资产 RBAC 过滤）
 */
csilk_json_t* mf_ai_repo_active_cashflow_schedules(csilk_db_pool_t* pool, int64_t user_id);
csilk_json_t*
mf_ai_repo_active_cashflow_schedules_ledger(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id);

/**
 * @brief 查询指定日期起同分类同金额出现 >= 2 次的疑似固定/订阅支出分组
 */
csilk_json_t*
mf_ai_repo_recurring_expenses_since(csilk_db_pool_t* pool, int64_t user_id, const char* since_date, int limit);
csilk_json_t* mf_ai_repo_recurring_expenses_since_ledger(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* since_date, int limit);

/**
 * @brief 查询指定月份模式（如 "2026-12%"）的日常收入总额（RBAC 过滤）
 */
double
mf_ai_repo_monthly_income_expenses_total(csilk_db_pool_t* pool, int64_t user_id, const char* month_pattern);
double mf_ai_repo_monthly_income_expenses_total_ledger(csilk_db_pool_t*       pool,
                                                       int64_t     user_id,
                                                       int64_t     ledger_id,
                                                       const char* month_pattern);

/**
 * @brief 查询指定月份模式（如 "2026-12%"）的收入/充值/转入交易总额与笔数（RBAC 过滤）
 */
int mf_ai_repo_monthly_tx_inflows(csilk_db_pool_t*       pool,
                                  int64_t     user_id,
                                  const char* month_pattern,
                                  double*     out_total,
                                  int64_t*    out_count);
int mf_ai_repo_monthly_tx_inflows_ledger(csilk_db_pool_t*       pool,
                                         int64_t     user_id,
                                         int64_t     ledger_id,
                                         const char* month_pattern,
                                         double*     out_total,
                                         int64_t*    out_count);

/**
 * @brief 从 exchange_rates 查询货币对的最新汇率（支持反向倒数折算）
 */
bool mf_ai_repo_exchange_rate_lookup(csilk_db_pool_t*       pool,
                                     const char* base,
                                     const char* target,
                                     double*     out_rate);

/**
 * @brief 查询用户/账本的每日市场脉搏报告（指定日期或最近 N 天）
 */
csilk_json_t* mf_ai_repo_news_reports_query(
    csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, const char* date_str, int64_t days);

/**
 * @brief 按月统计用户/账本的日常收入与支出趋势（RBAC 过滤，按月份降序 limit 条）
 */
csilk_json_t*
mf_ai_repo_monthly_cashflow_trend(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int limit);
