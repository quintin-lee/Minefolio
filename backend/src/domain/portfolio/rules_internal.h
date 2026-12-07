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

static int
pnl_acc_scale_fifo_lots(pnl_acc_t* acc, decimal_t ratio, bool is_reverse)
{
    if (!acc || decimal_cmp(ratio, decimal_one()) <= 0) {
        return 0;
    }
    for (size_t i = 0; i < acc->lot_count; i++) {
        decimal_t new_q = decimal_zero();
        decimal_t new_p = decimal_zero();
        decimal_t tmp = decimal_zero();
        if (is_reverse) {
            if (decimal_div(acc->lots[i].qty.units, ratio, 8, ROUND_HALF_UP, &new_q) !=
                    DECIMAL_OK ||
                decimal_mul(acc->lots[i].cost_per_unit.unit_price, ratio, &tmp) != DECIMAL_OK ||
                decimal_round(tmp, 8, ROUND_HALF_UP, &new_p) != DECIMAL_OK) {
                return -1;
            }
        } else {
            if (decimal_mul(acc->lots[i].qty.units, ratio, &tmp) != DECIMAL_OK ||
                decimal_round(tmp, 8, ROUND_HALF_UP, &new_q) != DECIMAL_OK ||
                decimal_div(acc->lots[i].cost_per_unit.unit_price, ratio, 8, ROUND_HALF_UP,
                            &new_p) != DECIMAL_OK) {
                return -1;
            }
        }
        acc->lots[i].qty = quantity_from_decimal(new_q);
        acc->lots[i].cost_per_unit = price_from_decimal(new_p, acc->cost_for_pnl.currency);
    }
    return 0;
}

static int
pnl_acc_apply_corporate_action(pnl_acc_t* acc, const mf_portfolio_trade_event_t* ev)
{
    if (!acc || !ev) {
        return 0;
    }
    if (strcmp(ev->type, "split") == 0 || strcmp(ev->type, "reverse_split") == 0) {
        bool is_rev = (strcmp(ev->type, "reverse_split") == 0);
        if (!quantity_is_positive(acc->qty) || decimal_cmp(ev->quantity.units, decimal_one()) <= 0) {
            return 0;
        }
        decimal_t next_q = decimal_zero();
        decimal_t tmp = decimal_zero();
        if (is_rev) {
            if (decimal_div(acc->qty.units, ev->quantity.units, 8, ROUND_HALF_UP, &next_q) !=
                DECIMAL_OK) {
                return -1;
            }
        } else {
            if (decimal_mul(acc->qty.units, ev->quantity.units, &tmp) != DECIMAL_OK ||
                decimal_round(tmp, 8, ROUND_HALF_UP, &next_q) != DECIMAL_OK) {
                return -1;
            }
        }
        acc->qty = quantity_from_decimal(next_q);
        if (acc->fifo && acc->lot_count > 0) {
            return pnl_acc_scale_fifo_lots(acc, ev->quantity.units, is_rev);
        }
        return 0;
    }
    if (strcmp(ev->type, "stock_dividend") == 0) {
        acc->has_trade_events = true;
        if (!quantity_is_positive(ev->quantity)) {
            return 0;
        }
        if (quantity_add(acc->qty, ev->quantity, &acc->qty) != DECIMAL_OK) {
            return -1;
        }
        if (acc->fifo) {
            return pnl_acc_push_lot(acc, ev->quantity, money_zero(acc->cost_for_pnl.currency));
        }
        return 0;
    }
    if (strcmp(ev->type, "drip") == 0) {
        acc->has_trade_events = true;
        money_t drip_cost = ev->amount;
        if (money_is_zero(drip_cost) && decimal_is_positive(ev->price.unit_price) &&
            quantity_is_positive(ev->quantity)) {
            if (price_times_quantity(ev->price, ev->quantity, &drip_cost) != DECIMAL_OK) {
                return -1;
            }
        }
        if (money_add(drip_cost, ev->fee, &drip_cost) != DECIMAL_OK ||
            money_add(acc->cost_for_pnl, drip_cost, &acc->cost_for_pnl) != DECIMAL_OK ||
            quantity_add(acc->qty, ev->quantity, &acc->qty) != DECIMAL_OK) {
            return -1;
        }
        if (acc->fifo) {
            return pnl_acc_push_lot(acc, ev->quantity, drip_cost);
        }
        return 0;
    }
    return 0;
}

static void
pnl_replay_step_qty(const mf_portfolio_trade_event_t* ev,
                    quantity_t*                       running_qty,
                    price_t*                          last_price)
{
    if (strcmp(ev->type, "buy") == 0 || strcmp(ev->type, "drip") == 0 ||
        strcmp(ev->type, "stock_dividend") == 0) {
        quantity_t prev = *running_qty;
        if (quantity_add(*running_qty, ev->quantity, running_qty) != DECIMAL_OK) {
            *running_qty = prev;
        }
    } else if (strcmp(ev->type, "sell") == 0) {
        if (quantity_sub(*running_qty, ev->quantity, running_qty) != DECIMAL_OK ||
            quantity_is_negative(*running_qty)) {
            *running_qty = quantity_zero();
        }
    } else if ((strcmp(ev->type, "split") == 0 || strcmp(ev->type, "reverse_split") == 0) &&
               quantity_is_positive(*running_qty) &&
               decimal_cmp(ev->quantity.units, decimal_one()) > 0) {
        bool      is_rev = (strcmp(ev->type, "reverse_split") == 0);
        decimal_t nq = decimal_zero();
        decimal_t tmp = decimal_zero();
        if (is_rev) {
            if (decimal_div(running_qty->units, ev->quantity.units, 8, ROUND_HALF_UP, &nq) ==
                DECIMAL_OK) {
                *running_qty = quantity_from_decimal(nq);
            }
            if (decimal_is_positive(last_price->unit_price) &&
                decimal_mul(last_price->unit_price, ev->quantity.units, &tmp) == DECIMAL_OK &&
                decimal_round(tmp, 8, ROUND_HALF_UP, &nq) == DECIMAL_OK) {
                *last_price = price_from_decimal(nq, last_price->currency);
            }
        } else {
            if (decimal_mul(running_qty->units, ev->quantity.units, &tmp) == DECIMAL_OK &&
                decimal_round(tmp, 8, ROUND_HALF_UP, &nq) == DECIMAL_OK) {
                *running_qty = quantity_from_decimal(nq);
            }
            if (decimal_is_positive(last_price->unit_price) &&
                decimal_div(last_price->unit_price, ev->quantity.units, 8, ROUND_HALF_UP, &nq) ==
                    DECIMAL_OK) {
                *last_price = price_from_decimal(nq, last_price->currency);
            }
        }
    }
}
