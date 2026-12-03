#pragma once

#include "domain/holding_import/entity.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 规范化资产名称（去前后空白、剔除末尾省略号 "..." / "…"）
 */
void mf_holding_import_normalize_name(const char* in, char* out, size_t out_cap);

/**
 * @brief 对多张滚动截屏中交界处重复出现的持仓项进行合并去重
 *
 * 当两条记录规范化代码（若非空）或规范化名称相同，且市值差值 <= 0.01 时合并，
 * 保留字段更完整或置信度更高的记录，并在保留记录上标记 merged_duplicate = true。
 *
 * @param items 原始条目数组（原地重排）
 * @param count 原始条目数量
 * @return 去重后的有效条目数量
 */
size_t mf_holding_import_dedup_items(mf_holding_raw_item_t* items, size_t count);

/**
 * @brief 对行情搜索返回的候选标的进行相关性与 A/C 份额打分
 *
 * @param raw_name          截图识别名称
 * @param raw_symbol        截图识别代码（可为空）
 * @param cand_name         候选标的名称
 * @param cand_symbol       候选标的代码
 * @param cand_source       候选行情源
 * @param out_needs_confirm 若名称存在截断或缺少 A/C 后缀提示时置 true（可为 NULL）
 * @return 匹配分值（越高越优）
 */
int mf_holding_import_score_candidate(const char* raw_name,
                                      const char* raw_symbol,
                                      const char* cand_name,
                                      const char* cand_symbol,
                                      const char* cand_source,
                                      bool*       out_needs_confirm);

/**
 * @brief 清理 OCR 数字字符串（去除千分位逗号、货币符号、+、% 等）并解析为 decimal_t
 *
 * @return 0 成功，-1 空串或非法格式
 */
int mf_holding_import_parse_decimal(const char* raw, decimal_t* out);

/**
 * @brief 基于定点算术完成缺失成本/份额推导与交叉验算
 *
 * @param raw            原始抽取条目
 * @param latest_nav_str 官方最新净值字符串（无则传 NULL 或空串）
 * @param is_investment  是否属于投资类标的（stock/fund/bond/crypto）
 * @param out            输出推导与验算结果
 * @return 0 成功，-1 参数非法
 */
int mf_holding_import_derive_and_verify(const mf_holding_raw_item_t* raw,
                                        const char*                  latest_nav_str,
                                        bool                         is_investment,
                                        mf_holding_derived_t*        out);

/**
 * @brief 对比目标持仓与账户存量资产，计算校准动作与差额交易参数
 *
 * @param target        推导后的目标持仓
 * @param existing      已匹配的存量资产（无匹配传 NULL）
 * @param is_investment 是否投资类标的
 * @param out           输出 Diff 动作与交易单价/金额
 */
void mf_holding_import_compute_diff(const mf_holding_derived_t*  target,
                                    const mf_holding_existing_t* existing,
                                    bool                         is_investment,
                                    mf_holding_diff_t*           out);

/**
 * @brief 将枚举状态转换为 API 协议字符串
 */
const char* mf_holding_verify_status_str(mf_holding_verify_status_t status);
const char* mf_holding_action_str(mf_holding_action_t action);

#ifdef __cplusplus
}
#endif
