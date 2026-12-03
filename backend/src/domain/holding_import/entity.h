#pragma once

#include "core/financial/decimal.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 持仓截图识别交叉验算状态
 */
typedef enum {
    MF_HOLDING_VERIFY_OK = 0,         /**< 交叉验算误差 <= 1.5% */
    MF_HOLDING_VERIFY_WARN = 1,       /**< 误差在 (1.5%, 5%]，可能存在净值延迟或估值差 */
    MF_HOLDING_VERIFY_MISMATCH = 2,   /**< 误差 > 5%，疑似 OCR 错位或 A/C 份额匹配错误 */
    MF_HOLDING_VERIFY_UNVERIFIED = 3, /**< 非投资现金类或缺乏公开净值，未执行净值交叉验算 */
} mf_holding_verify_status_t;

/**
 * @brief 持仓对账动作类型
 */
typedef enum {
    MF_HOLDING_ACT_CREATE_INVESTMENT = 0,       /**< 目标账户内新建投资资产 + 期初建仓 */
    MF_HOLDING_ACT_RECONCILE_BUY = 1,           /**< 存量持仓增加，生成校准买入 */
    MF_HOLDING_ACT_RECONCILE_SELL = 2,          /**< 存量持仓减少，生成校准卖出 */
    MF_HOLDING_ACT_UPDATE_COST_OR_NAV_ONLY = 3, /**< 份额不变，仅更新净值或无流水资产成本 */
    MF_HOLDING_ACT_CREATE_CASH = 4,             /**< 新建现金/存款/非标理财资产 */
    MF_HOLDING_ACT_UPDATE_VALUE = 5,            /**< 更新已有现金/非标理财余额 */
    MF_HOLDING_ACT_UNCHANGED = 6,               /**< 持仓无实质变化 */
} mf_holding_action_t;

/**
 * @brief 多模态识别输出的原始持仓条目（严格保持字符串数字）
 */
typedef struct {
    char   raw_name[128];
    char   raw_symbol[32];
    char   asset_type_hint[32];
    char   currency[16];
    char   market_value_str[64];
    char   quantity_str[64];
    char   unit_cost_str[64];
    char   cost_basis_str[64];
    char   holding_pnl_str[64];
    char   holding_pnl_pct_str[64];
    char   current_price_str[64];
    double confidence;
    int    source_image_index;
    bool   merged_duplicate;
} mf_holding_raw_item_t;

/**
 * @brief 行情搜索候选标的与匹配分值
 */
typedef struct {
    char symbol[32];
    char name[128];
    char source[32];
    int  score;
} mf_holding_candidate_t;

/**
 * @brief 经定点算术推导与交叉验算后的目标持仓状态
 */
typedef struct {
    decimal_t                  quantity;
    decimal_t                  cost_basis;
    decimal_t                  market_value;
    decimal_t                  latest_nav;
    bool                       derived_quantity;
    bool                       derived_cost_basis;
    mf_holding_verify_status_t verify_status;
    decimal_t                  verify_error_pct;
    bool                       default_selected;
} mf_holding_derived_t;

/**
 * @brief 目标账户中已存在的匹配资产快照
 */
typedef struct {
    int64_t   asset_id;
    char      name[128];
    char      symbol[32];
    char      asset_type[32];
    decimal_t quantity;
    decimal_t cost_basis;
    decimal_t net_value;
    decimal_t current_value;
    int       tx_count;
} mf_holding_existing_t;

/**
 * @brief 持仓对账 Diff 决策结果
 */
typedef struct {
    mf_holding_action_t action;
    decimal_t           delta_quantity;
    decimal_t           delta_cost_basis;
    decimal_t           eff_tx_price;
    decimal_t           eff_tx_amount;
    bool                cost_fallback_warn;
    bool                cost_drift_readonly_warn;
} mf_holding_diff_t;

#ifdef __cplusplus
}
#endif
