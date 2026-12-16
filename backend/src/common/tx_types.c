/**
 * @file tx_types.c
 * @brief 交易类型元数据注册表与资金流动方向推导实现（Financial Core 驱动）
 */

#include "tx_types.h"
#include <string.h>

static const tx_type_t TX_TYPES[] = {
    {"deposit",      "存入",   "in",  "out", "in",  0, 1},
    {"withdrawal",   "取出",   "out", "in",  "out", 0, 1},
    {"withdraw",     "取出",   "out", "in",  "out", 0, 1},
    {"expense",      "支出",   "out", "in",  "out", 0, 1},
    {"buy",          "买入",   "in",  "out", "out", 1, 1},
    {"sell",         "卖出",   "out", "in",  "in",  1, 1},
    {"transfer_in",  "转入",   "in",  "out", "in",  0, 0},
    {"transfer_out", "转出",   "out", "in",  "out", 0, 0},
    {"fee",          "手续费", "out", "out", "out", 0, 1},
    {"tax",          "税金",   "out", "out", "out", 0, 1},
    {"adjustment",   "调整",   "in",  "out", "in",  0, 0},
    {"income",       "收益",   "in",  "in",  "in",  0, 1},
    {"loss",         "亏损",   "out", "out", "out", 0, 1},
    {"dividend",     "分红",   "in",  "in",  "in",  0, 1},
    {"interest",     "利息",   "in",  "out", "in",  0, 1},
    {"split",          "拆股",     "in",  "out", "in",  1, 1},
    {"reverse_split",  "合股",     "out", "out", "out", 1, 1},
    {"stock_dividend", "送股",     "in",  "out", "in",  1, 1},
    {"drip",           "分红再投", "in",  "out", "in",  1, 1},
};

const tx_type_t*
tx_type_lookup(const char* type)
{
    if (!type) {
        return NULL;
    }
    for (size_t i = 0; i < sizeof(TX_TYPES) / sizeof(TX_TYPES[0]); i++) {
        if (strcmp(TX_TYPES[i].code, type) == 0) {
            return &TX_TYPES[i];
        }
    }
    return NULL;
}

money_t
tx_delta_m(const char* type, money_t amount, price_t price, quantity_t qty)
{
    (void)price;
    (void)qty;
    const tx_type_t* t = tx_type_lookup(type);
    if (!t) {
        return money_zero(amount.currency);
    }
    return strcmp(t->balance_dir, "in") == 0 ? amount : money_neg(amount);
}

static money_t
tx_linked_delta_m(const char* type, money_t amount)
{
    const tx_type_t* t = tx_type_lookup(type);
    if (!t) {
        return money_zero(amount.currency);
    }
    return strcmp(t->linked_dir, "in") == 0 ? amount : money_neg(amount);
}

money_t
tx_effective_ldelta_m(const char* type, money_t amount, money_t tdelta)
{
    if (!type) {
        return money_zero(amount.currency);
    }
    if (strcmp(type, "transfer_in") == 0 || strcmp(type, "transfer_out") == 0) {
        return money_neg(tdelta);
    }
    return tx_linked_delta_m(type, amount);
}