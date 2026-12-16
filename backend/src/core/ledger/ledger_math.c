#include "core/ledger/ledger_internal.h"
#include <string.h>
#include <strings.h>

/**
 * @file ledger_math.c
 * @brief 账本纯数学算子实现（无数据库副作用）
 *
 * 本文件实现两类能力：
 * 1. 交易类型字符串与枚举的双向映射；
 * 2. 加仓/减仓/盈亏的定点数计算（加权平均成本法与 FIFO 法）。
 * 所有函数都是「纯计算」或只在 FIFO 路径读写 lot 表，不修改持仓/余额主状态，
 * 因此可被引擎在事务内安全调用。
 */

/**
 * @brief 交易类型字符串转枚举（大小写不敏感）
 *
 * 支持的别名：deposit/income → 存入，withdraw/withdrawal/expense → 取出，
 * 其余类型名与枚举一一对应；未知字符串返回 LEDGER_TX_UNKNOWN。
 * 别名映射兼容历史数据与不同导入来源的命名差异。
 *
 * @param str 交易类型字符串（可为 NULL/空串）
 * @return 对应的 ledger_tx_type_t；无法识别返回 LEDGER_TX_UNKNOWN
 */
ledger_tx_type_t
ledger_tx_type_from_str(const char* str)
{
    if (!str || !str[0]) {
        return LEDGER_TX_UNKNOWN;
    }
    if (strcasecmp(str, "buy") == 0) {
        return LEDGER_TX_BUY;
    }
    if (strcasecmp(str, "sell") == 0) {
        return LEDGER_TX_SELL;
    }
    if (strcasecmp(str, "deposit") == 0 || strcasecmp(str, "income") == 0) {
        return LEDGER_TX_DEPOSIT;
    }
    if (strcasecmp(str, "withdraw") == 0 || strcasecmp(str, "withdrawal") == 0 ||
        strcasecmp(str, "expense") == 0) {
        return LEDGER_TX_WITHDRAW;
    }
    if (strcasecmp(str, "transfer_in") == 0) {
        return LEDGER_TX_TRANSFER_IN;
    }
    if (strcasecmp(str, "transfer_out") == 0) {
        return LEDGER_TX_TRANSFER_OUT;
    }
    if (strcasecmp(str, "dividend") == 0) {
        return LEDGER_TX_DIVIDEND;
    }
    if (strcasecmp(str, "interest") == 0) {
        return LEDGER_TX_INTEREST;
    }
    if (strcasecmp(str, "fee") == 0) {
        return LEDGER_TX_FEE;
    }
    if (strcasecmp(str, "tax") == 0) {
        return LEDGER_TX_TAX;
    }
    if (strcasecmp(str, "adjustment") == 0) {
        return LEDGER_TX_ADJUSTMENT;
    }
    if (strcasecmp(str, "loss") == 0) {
        return LEDGER_TX_LOSS;
    }
    if (strcasecmp(str, "split") == 0) {
        return LEDGER_TX_SPLIT;
    }
    if (strcasecmp(str, "reverse_split") == 0) {
        return LEDGER_TX_REVERSE_SPLIT;
    }
    if (strcasecmp(str, "stock_dividend") == 0) {
        return LEDGER_TX_STOCK_DIVIDEND;
    }
    if (strcasecmp(str, "drip") == 0) {
        return LEDGER_TX_DRIP;
    }
    return LEDGER_TX_UNKNOWN;
}

/**
 * @brief 交易类型枚举转规范化字符串
 *
 * 是 ledger_tx_type_from_str() 的逆操作：输出统一为小写规范名
 * （如 LEDGER_TX_DEPOSIT → "deposit"），未知值返回 "unknown"。
 * 规范化结果用于写库与 JSON 输出，避免同一类型出现多种别名。
 *
 * @param type 交易类型枚举
 * @return 规范化的类型字符串（静态存储期）
 */
const char*
ledger_tx_type_to_str(ledger_tx_type_t type)
{
    switch (type) {
    case LEDGER_TX_BUY:
        return "buy";
    case LEDGER_TX_SELL:
        return "sell";
    case LEDGER_TX_DEPOSIT:
        return "deposit";
    case LEDGER_TX_WITHDRAW:
        return "withdraw";
    case LEDGER_TX_TRANSFER_IN:
        return "transfer_in";
    case LEDGER_TX_TRANSFER_OUT:
        return "transfer_out";
    case LEDGER_TX_DIVIDEND:
        return "dividend";
    case LEDGER_TX_INTEREST:
        return "interest";
    case LEDGER_TX_FEE:
        return "fee";
    case LEDGER_TX_TAX:
        return "tax";
    case LEDGER_TX_ADJUSTMENT:
        return "adjustment";
    case LEDGER_TX_LOSS:
        return "loss";
    case LEDGER_TX_SPLIT:
        return "split";
    case LEDGER_TX_REVERSE_SPLIT:
        return "reverse_split";
    case LEDGER_TX_STOCK_DIVIDEND:
        return "stock_dividend";
    case LEDGER_TX_DRIP:
        return "drip";
    default:
        return "unknown";
    }
}

/* =========================================================================
 * 纯数学计算算子 (Pure Mathematical Operators)
 * ========================================================================= */

/**
 * @brief 计算加仓后的新持仓份额与加权平均成本基础
 *
 * 公式（加权平均成本法）：
 * - buy_amount = buy_price * buy_qty；
 * - buy_total  = buy_amount + buy_fee（手续费计入成本基础）；
 * - new_qty    = prev_qty + buy_qty；
 * - new_cost   = prev_cost + buy_total。
 *
 * 输出参数在校验失败时不会写入，调用方需检查返回值。
 *
 * @param prev_qty  加仓前持仓份额
 * @param prev_cost 加仓前总成本
 * @param buy_qty   本次买入份额（非负）
 * @param buy_price 本次买入成交单价
 * @param buy_fee   本次买入手续费
 * @param out_qty   输出加仓后总份额
 * @param out_cost  输出加仓后总成本
 * @return 0 成功；<0 参数非法、份额为负或定点运算溢出
 */
int
ledger_calc_buy_position(quantity_t  prev_qty,
                         money_t     prev_cost,
                         quantity_t  buy_qty,
                         price_t     buy_price,
                         money_t     buy_fee,
                         quantity_t* out_qty,
                         money_t*    out_cost)
{
    if (!out_qty || !out_cost) {
        return -1;
    }
    if (quantity_is_negative(buy_qty)) {
        return -1;
    }

    // new_qty = prev_qty + buy_qty
    if (quantity_add(prev_qty, buy_qty, out_qty) != DECIMAL_OK) {
        return -1;
    }

    // buy_amount = buy_price * buy_qty
    money_t buy_gross;
    if (price_times_quantity(buy_price, buy_qty, &buy_gross) != DECIMAL_OK) {
        return -1;
    }

    // buy_total = buy_gross + buy_fee
    money_t buy_total;
    if (money_add(buy_gross, buy_fee, &buy_total) != DECIMAL_OK) {
        return -1;
    }

    // new_cost = prev_cost + buy_total
    if (money_add(prev_cost, buy_total, out_cost) != DECIMAL_OK) {
        return -1;
    }
    return 0;
}

/**
 * @brief 计算减仓后的持仓份额、成本扣减额与已实现盈亏（加权平均成本法）
 *
 * 两条路径：
 * 1. 全部卖出（sell_qty == prev_qty）：直接清空持仓，成本扣减额等于全部历史成本；
 * 2. 部分卖出：ratio = sell_qty / prev_qty（12 位精度），
 *    cost_reduction = round(prev_cost * ratio, 币种精度)，
 *    new_cost = prev_cost - cost_reduction。
 *
 * 两者共同的盈亏公式：realized_pnl = (sell_price*sell_qty - sell_fee) - cost_reduction。
 * 函数会校验卖出份额非负且不超出持仓，否则返回 -1。
 *
 * @param prev_qty          减仓前总份额
 * @param prev_cost         减仓前总成本
 * @param sell_qty          本次卖出份额
 * @param sell_price        本次卖出成交单价
 * @param sell_fee          本次卖出手续费
 * @param out_qty           输出减仓后剩余份额
 * @param out_cost          输出减仓后剩余成本
 * @param out_cost_reduction 输出扣减的持仓成本
 * @param out_realized_pnl  输出本次卖出实现的净盈亏额
 * @return 0 成功；<0 参数非法、持仓不足或定点运算溢出
 */
int
ledger_calc_sell_position(quantity_t  prev_qty,
                          money_t     prev_cost,
                          quantity_t  sell_qty,
                          price_t     sell_price,
                          money_t     sell_fee,
                          quantity_t* out_qty,
                          money_t*    out_cost,
                          money_t*    out_cost_reduction,
                          money_t*    out_realized_pnl)
{
    if (!out_qty || !out_cost || !out_cost_reduction || !out_realized_pnl) {
        return -1;
    }
    if (quantity_is_negative(sell_qty) || quantity_cmp(sell_qty, prev_qty) > 0) {
        return -1; // Insufficient quantity
    }

    // 全部卖出：份额清零，扣减全部历史成本
    if (quantity_cmp(sell_qty, prev_qty) == 0) {
        *out_qty = quantity_zero();
        *out_cost_reduction = prev_cost;
        *out_cost = money_zero(prev_cost.currency);

        money_t sell_gross;
        if (price_times_quantity(sell_price, sell_qty, &sell_gross) != DECIMAL_OK) {
            return -1;
        }
        money_t sell_net;
        if (money_sub(sell_gross, sell_fee, &sell_net) != DECIMAL_OK) {
            return -1;
        }
        if (money_sub(sell_net, prev_cost, out_realized_pnl) != DECIMAL_OK) {
            return -1;
        }
        return 0;
    }

    // 部分卖出：按卖出比例同比例扣减成本基础
    // ratio = sell_qty / prev_qty
    decimal_t ratio;
    if (decimal_div(sell_qty.units, prev_qty.units, 12, ROUND_HALF_UP, &ratio) != DECIMAL_OK) {
        return -1;
    }

    // cost_reduction = prev_cost * ratio
    decimal_t red_dec;
    if (decimal_mul(prev_cost.amount, ratio, &red_dec) != DECIMAL_OK) {
        return -1;
    }
    uint8_t prec = currency_precision(prev_cost.currency);
    if (decimal_round(red_dec, (int32_t)prec, ROUND_HALF_UP, &out_cost_reduction->amount) !=
        DECIMAL_OK) {
        return -1;
    }
    out_cost_reduction->currency = prev_cost.currency;

    // new_qty = prev_qty - sell_qty
    if (quantity_sub(prev_qty, sell_qty, out_qty) != DECIMAL_OK) {
        return -1;
    }

    // new_cost = prev_cost - cost_reduction
    if (money_sub(prev_cost, *out_cost_reduction, out_cost) != DECIMAL_OK) {
        return -1;
    }

    // realized_pnl = (sell_gross - sell_fee) - cost_reduction
    money_t sell_gross;
    if (price_times_quantity(sell_price, sell_qty, &sell_gross) != DECIMAL_OK) {
        return -1;
    }
    money_t sell_net;
    if (money_sub(sell_gross, sell_fee, &sell_net) != DECIMAL_OK) {
        return -1;
    }
    if (money_sub(sell_net, *out_cost_reduction, out_realized_pnl) != DECIMAL_OK) {
        return -1;
    }

    return 0;
}

/**
 * @brief 按 FIFO（先进先出）法计算减仓结果，并逐批次核销持仓（Lot Deduct）
 *
 * 与加权平均法不同，FIFO 按买入时间顺序从最早的批次开始扣减：
 * 1. 先遍历所有未平仓 lot，汇总可用总份额与总成本；
 * 2. 校验卖出份额不超过可用总量；
 * 3. 从最早的 lot 开始，每批取 min(lot_remaining, sell_remaining) 扣减，
 *    通过 tx_lot_deduct() 持久化批次的剩余份额与平仓状态；
 * 4. 汇总扣减成本，计算剩余持仓、成本及已实现盈亏。
 *
 * 注意：本函数会写数据库（lot 扣减），必须在事务中调用；
 * 若后续步骤失败，调用方需回滚事务以保证批次状态一致。
 *
 * @param pool               数据库连接池
 * @param user_id            用户 ID（须为正）
 * @param asset_id           资产 ID（须为正）
 * @param sell_qty           本次卖出份额（须为正）
 * @param sell_price         本次卖出成交单价
 * @param sell_fee           本次卖出手续费
 * @param out_qty            输出减仓后剩余总份额
 * @param out_cost           输出减仓后剩余总成本
 * @param out_cost_reduction 输出扣减的持仓成本
 * @param out_realized_pnl   输出本次卖出实现的净盈亏额
 * @return 0 成功；<0 参数非法、无可用批次、持仓不足或运算/数据库错误
 */
int
ledger_calc_sell_position_fifo(csilk_db_pool_t* pool,
                               int64_t          user_id,
                               int64_t          asset_id,
                               quantity_t       sell_qty,
                               price_t          sell_price,
                               money_t          sell_fee,
                               quantity_t*      out_qty,
                               money_t*         out_cost,
                               money_t*         out_cost_reduction,
                               money_t*         out_realized_pnl)
{
    if (!pool || user_id <= 0 || asset_id <= 0 || !out_qty || !out_cost || !out_cost_reduction ||
        !out_realized_pnl) {
        return -1;
    }
    if (quantity_is_negative(sell_qty) || quantity_is_zero(sell_qty)) {
        return -1;
    }

    csilk_json_t* lots = tx_lots_get_open(pool, user_id, asset_id);
    if (!lots || csilk_json_array_size(lots) == 0) {
        if (lots) {
            csilk_json_free(lots);
        }
        return -1; // Insufficient shares (no open lots)
    }

    currency_t cur = sell_price.currency;
    size_t     lot_count = csilk_json_array_size(lots);

    // 1. 汇总所有未平仓 lot 的可用份额与总成本
    quantity_t total_avail_qty = quantity_zero();
    money_t    total_avail_cost = money_zero(cur);

    for (size_t i = 0; i < lot_count; i++) {
        const csilk_json_t* lot_obj = csilk_json_array_get(lots, i);
        quantity_t          rem_q = db_get_quantity(lot_obj, "remaining_quantity");
        price_t             cpu = db_get_price(lot_obj, "cost_per_unit", cur);
        if (quantity_add(total_avail_qty, rem_q, &total_avail_qty) != DECIMAL_OK) {
            csilk_json_free(lots);
            return -1;
        }

        money_t lot_cost;
        if (price_times_quantity(cpu, rem_q, &lot_cost) != DECIMAL_OK ||
            money_add(total_avail_cost, lot_cost, &total_avail_cost) != DECIMAL_OK) {
            csilk_json_free(lots);
            return -1;
        }
    }

    if (quantity_cmp(sell_qty, total_avail_qty) > 0) {
        csilk_json_free(lots);
        return -1; // Insufficient shares
    }

    // 2. 按买入顺序逐批次扣减，直到卖够份额
    quantity_t sell_remaining = sell_qty;
    money_t    total_cost_reduction = money_zero(cur);

    for (size_t i = 0; i < lot_count; i++) {
        if (quantity_is_zero(sell_remaining)) {
            break;
        }

        const csilk_json_t* lot_obj = csilk_json_array_get(lots, i);
        int64_t             lot_id = db_get_int(lot_obj, "id");
        quantity_t          lot_rem = db_get_quantity(lot_obj, "remaining_quantity");
        price_t             cpu = db_get_price(lot_obj, "cost_per_unit", cur);

        quantity_t deduct_qty;
        if (quantity_cmp(lot_rem, sell_remaining) <= 0) {
            deduct_qty = lot_rem;
        } else {
            deduct_qty = sell_remaining;
        }

        money_t lot_cost_red;
        if (price_times_quantity(cpu, deduct_qty, &lot_cost_red) != DECIMAL_OK ||
            money_add(total_cost_reduction, lot_cost_red, &total_cost_reduction) != DECIMAL_OK) {
            csilk_json_free(lots);
            return -1;
        }

        quantity_t new_rem;
        if (quantity_sub(lot_rem, deduct_qty, &new_rem) != DECIMAL_OK) {
            csilk_json_free(lots);
            return -1;
        }
        bool is_closed = quantity_is_zero(new_rem);

        if (tx_lot_deduct(pool, user_id, lot_id, deduct_qty, new_rem, is_closed) != 0) {
            csilk_json_free(lots);
            return -1;
        }

        if (quantity_sub(sell_remaining, deduct_qty, &sell_remaining) != DECIMAL_OK) {
            csilk_json_free(lots);
            return -1;
        }
    }

    csilk_json_free(lots);

    // 3. 汇总最终持仓状态与已实现盈亏
    if (quantity_sub(total_avail_qty, sell_qty, out_qty) != DECIMAL_OK) {
        return -1;
    }
    if (quantity_is_zero(*out_qty)) {
        *out_cost = money_zero(cur);
    } else {
        if (money_sub(total_avail_cost, total_cost_reduction, out_cost) != DECIMAL_OK) {
            return -1;
        }
        if (money_is_negative(*out_cost)) {
            *out_cost = money_zero(cur);
        }
    }
    *out_cost_reduction = total_cost_reduction;

    // 卖出总额 = 成交价 × 卖出份额
    money_t sell_gross;
    if (price_times_quantity(sell_price, sell_qty, &sell_gross) != DECIMAL_OK) {
        return -1;
    }

    // 净收入 = 卖出总额 - 手续费
    money_t sell_net;
    if (money_sub(sell_gross, sell_fee, &sell_net) != DECIMAL_OK) {
        return -1;
    }

    // 已实现盈亏 = 净收入 - 累计成本扣减
    if (money_sub(sell_net, total_cost_reduction, out_realized_pnl) != DECIMAL_OK) {
        return -1;
    }

    return 0;
}

/**
 * @brief 计算浮动盈亏（未实现盈亏）
 *
 * 公式：unrealized_pnl = net_val * qty - cost_basis。
 * 其中 net_val 是扣除卖出费用后的单位净值，因此结果为净口径的浮盈/浮亏。
 *
 * @param qty               当前持仓份额
 * @param net_val           单位净值（单价）
 * @param cost_basis        当前持仓成本基础
 * @param out_unrealized_pnl 输出浮动盈亏，不可为 NULL
 * @return 0 成功；<0 输出指针为空或定点运算失败
 */
int
ledger_calc_unrealized_pnl(quantity_t qty,
                           price_t    net_val,
                           money_t    cost_basis,
                           money_t*   out_unrealized_pnl)
{
    if (!out_unrealized_pnl) {
        return -1;
    }
    money_t mkt_val;
    if (price_times_quantity(net_val, qty, &mkt_val) != DECIMAL_OK) {
        return -1;
    }
    return money_sub(mkt_val, cost_basis, out_unrealized_pnl) == DECIMAL_OK ? 0 : -1;
}

int
ledger_calc_split_position(quantity_t  prev_qty,
                           money_t     prev_cost,
                           price_t     prev_net,
                           decimal_t   ratio,
                           bool        is_reverse,
                           quantity_t* out_qty,
                           money_t*    out_cost,
                           price_t*    out_net)
{
    if (!out_qty || !out_cost || !out_net) {
        return -1;
    }
    if (!quantity_is_positive(prev_qty) || decimal_cmp(ratio, decimal_one()) <= 0) {
        return -1;
    }

    decimal_t next_units = decimal_zero();
    if (is_reverse) {
        if (decimal_div(prev_qty.units, ratio, 8, ROUND_HALF_UP, &next_units) != DECIMAL_OK) {
            return -1;
        }
    } else {
        decimal_t raw = decimal_zero();
        if (decimal_mul(prev_qty.units, ratio, &raw) != DECIMAL_OK ||
            decimal_round(raw, 8, ROUND_HALF_UP, &next_units) != DECIMAL_OK) {
            return -1;
        }
    }
    if (!decimal_is_positive(next_units)) {
        return -1;
    }

    price_t next_net = prev_net;
    if (decimal_is_positive(prev_net.unit_price)) {
        decimal_t np = decimal_zero();
        if (is_reverse) {
            decimal_t raw = decimal_zero();
            if (decimal_mul(prev_net.unit_price, ratio, &raw) != DECIMAL_OK ||
                decimal_round(raw, 8, ROUND_HALF_UP, &np) != DECIMAL_OK) {
                return -1;
            }
        } else {
            if (decimal_div(prev_net.unit_price, ratio, 8, ROUND_HALF_UP, &np) != DECIMAL_OK) {
                return -1;
            }
        }
        next_net = price_from_decimal(np, prev_net.currency);
    }

    *out_qty = quantity_from_decimal(next_units);
    *out_cost = prev_cost;
    *out_net = next_net;
    return 0;
}

int
ledger_calc_stock_dividend_position(quantity_t  prev_qty,
                                    money_t     prev_cost,
                                    price_t     prev_net,
                                    quantity_t  bonus_qty,
                                    quantity_t* out_qty,
                                    money_t*    out_cost,
                                    price_t*    out_net)
{
    if (!out_qty || !out_cost || !out_net) {
        return -1;
    }
    if (quantity_is_negative(prev_qty) || !quantity_is_positive(bonus_qty)) {
        return -1;
    }

    quantity_t next_qty;
    if (quantity_add(prev_qty, bonus_qty, &next_qty) != DECIMAL_OK ||
        !quantity_is_positive(next_qty)) {
        return -1;
    }

    price_t next_net = prev_net;
    if (quantity_is_positive(prev_qty) && decimal_is_positive(prev_net.unit_price)) {
        decimal_t total_val = decimal_zero();
        decimal_t adj = decimal_zero();
        if (decimal_mul(prev_net.unit_price, prev_qty.units, &total_val) != DECIMAL_OK ||
            decimal_div(total_val, next_qty.units, 8, ROUND_HALF_UP, &adj) != DECIMAL_OK) {
            return -1;
        }
        next_net = price_from_decimal(adj, prev_net.currency);
    }

    *out_qty = next_qty;
    *out_cost = prev_cost;
    *out_net = next_net;
    return 0;
}

int
ledger_calc_drip_position(quantity_t  prev_qty,
                          money_t     prev_cost,
                          quantity_t  drip_qty,
                          price_t     drip_price,
                          money_t     drip_amount,
                          money_t     drip_fee,
                          quantity_t* out_qty,
                          money_t*    out_cost)
{
    if (!out_qty || !out_cost) {
        return -1;
    }
    if (!quantity_is_positive(drip_qty) || money_is_negative(drip_fee)) {
        return -1;
    }

    money_t eff_amt = drip_amount;
    if (money_is_zero(eff_amt) && decimal_is_positive(drip_price.unit_price)) {
        if (price_times_quantity(drip_price, drip_qty, &eff_amt) != DECIMAL_OK) {
            return -1;
        }
    }
    if (money_is_negative(eff_amt)) {
        return -1;
    }

    money_t total_add;
    if (quantity_add(prev_qty, drip_qty, out_qty) != DECIMAL_OK ||
        money_add(eff_amt, drip_fee, &total_add) != DECIMAL_OK ||
        money_add(prev_cost, total_add, out_cost) != DECIMAL_OK) {
        return -1;
    }
    return 0;
}
