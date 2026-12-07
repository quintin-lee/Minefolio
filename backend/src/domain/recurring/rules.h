#pragma once

#include "domain/recurring/entity.h"
#include <stdbool.h>
#include <stddef.h>

/**
 * @brief 校验周期账单类型是否合法
 */
bool mf_recurring_is_valid_bill_type(const char* bill_type);

/**
 * @brief 判断账单类型是否必须绑定负债资产 (loan / installment / credit_card_bill)
 */
bool mf_recurring_requires_liability(const char* bill_type);

/**
 * @brief 判断账单类型是否支持摊还本息计算 (loan / installment)
 */
bool mf_recurring_supports_amortization(const char* bill_type);

/**
 * @brief 校验账单状态是否合法
 */
bool mf_recurring_is_valid_status(const char* status);

/**
 * @brief 规范化并校验周期账单实体（含 credit_card_bill 强制 auto_post=false 及剩余本金初始化）
 *
 * @param bill    待校验并规范化的账单结构体
 * @param err_buf 错误消息缓冲
 * @param err_len 缓冲长度
 * @return 0 合法，-1 非法
 */
int mf_recurring_rule_validate_and_normalize(mf_recurring_bill_t* bill,
                                             char*                err_buf,
                                             size_t               err_len);

/**
 * @brief 基于当前已还期数与起始日计算下一到期日与理论剩余本金
 *
 * @param bill                账单实体
 * @param override_remaining  显式指定的剩余本金（正数时优先于理论计算）
 * @return 0 成功，-1 失败
 */
int mf_recurring_rule_init_progress(mf_recurring_bill_t* bill, money_t override_remaining);

/**
 * @brief 计算指定期次的本息/费用拆分（统一入口：订阅/固定支出/贷款/分期/信用卡）
 */
int mf_recurring_rule_calc_next_period(const mf_recurring_bill_t* bill,
                                       money_t                    suggested_card_debt,
                                       mf_amort_period_t*         out_period);

/**
 * @brief 推进一期完成后的剩余本金、已完成期数与下一到期日
 */
int mf_recurring_rule_advance_after_post(mf_recurring_bill_t* bill,
                                         money_t              posted_principal,
                                         bool                 skipped);
