#pragma once

static int
pnl_acc_push_lot(pnl_acc_t* acc, quantity_t qty, money_t total_cost)
{
    if (!quantity_is_positive(qty)) {
        return 0;
    }
    if (acc->lot_count == acc->lot_cap) {
        size_t     new_cap = acc->lot_cap ? acc->lot_cap * 2 : 8;
        pnl_lot_t* grown = (pnl_lot_t*)realloc(acc->lots, new_cap * sizeof(pnl_lot_t));
        if (!grown) {
            return -1;
        }
        acc->lots = grown;
        acc->lot_cap = new_cap;
    }
    price_t cpu;
    if (money_div_quantity(total_cost, qty, 8, ROUND_HALF_UP, &cpu) != DECIMAL_OK) {
        return -1;
    }
    acc->lots[acc->lot_count].qty = qty;
    acc->lots[acc->lot_count].cost_per_unit = cpu;
    acc->lot_count++;
    return 0;
}

/**
 * @brief 按 FIFO 顺序扣减批次成本
 * @return 0 成功；1 批次不足（调用方回退到加权平均）；-1 算术失败
 */
static int
pnl_acc_consume_fifo(pnl_acc_t* acc, quantity_t sell_qty, money_t* out_cost)
{
    quantity_t lot_total = quantity_zero();
    for (size_t i = 0; i < acc->lot_count; i++) {
        if (quantity_add(lot_total, acc->lots[i].qty, &lot_total) != DECIMAL_OK) {
            return -1;
        }
    }
    if (quantity_cmp(lot_total, sell_qty) < 0) {
        return 1;
    }

    money_t    sold_cost = money_zero(acc->cost_for_pnl.currency);
    quantity_t remaining = sell_qty;
    for (size_t i = 0; i < acc->lot_count && quantity_is_positive(remaining); i++) {
        pnl_lot_t* lot = &acc->lots[i];
        if (!quantity_is_positive(lot->qty)) {
            continue;
        }
        quantity_t deduct = quantity_cmp(lot->qty, remaining) <= 0 ? lot->qty : remaining;
        money_t    lot_cost;
        if (price_times_quantity(lot->cost_per_unit, deduct, &lot_cost) != DECIMAL_OK ||
            money_add(sold_cost, lot_cost, &sold_cost) != DECIMAL_OK ||
            quantity_sub(lot->qty, deduct, &lot->qty) != DECIMAL_OK ||
            quantity_sub(remaining, deduct, &remaining) != DECIMAL_OK) {
            return -1;
        }
    }

    /* 压缩已耗尽的批次，保留仍有余量的批次顺序 */
    size_t w = 0;
    for (size_t i = 0; i < acc->lot_count; i++) {
        if (quantity_is_positive(acc->lots[i].qty)) {
            acc->lots[w++] = acc->lots[i];
        }
    }
    acc->lot_count = w;

    *out_cost = sold_cost;
    return 0;
}
