#include "core/ledger/ledger_internal.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "common/balance.h"
#include "common/tx_types.h"
#include "common/ledger_utils.h"
#include "services/market/exchange_rate_service.h"
#include "csilk/csilk.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/**
 * @file ledger_engine_ops.c
 * @brief 账本写操作集：交易回滚、日常收支、账户间调拨
 *
 * 与 ledger_engine.c 的分工：本文件处理非交易类账本事件（收支、转账）以及
 * 交易逆向回滚（ledger_reverse_tx）。所有多步更新都在独立保存点内完成，
 * 且都会使相关资产自业务日期起的快照失效，保证下次读取能重建出正确状态。
 */

/**
 * @brief 在保存点内应用/回滚单笔日常收支的余额变动，并使快照失效
 *
 * delta 的正负由调用方决定：apply 时收入为正、支出为负；reverse 时相反。
 * source_type 用于审计区分 "daily_expense" 与其 "daily_expense_reversal"。
 *
 * @param pool        数据库连接池
 * @param user_id     用户 ID
 * @param asset_id    资产 ID
 * @param delta       余额增量（带符号）
 * @param source_type 审计来源标识
 * @param expense_id  收支记录 ID
 * @param note        备注
 * @param event_date  业务日期（可 NULL，回退当天）
 * @param scope_name  保存点名称
 * @return 0 成功；<0 参数非法、余额变动/快照失效失败（已回滚）
 */
static int
apply_expense_delta(csilk_db_pool_t* pool,
                    int64_t          user_id,
                    int64_t          asset_id,
                    money_t          delta,
                    const char*      source_type,
                    int64_t          expense_id,
                    const char*      note,
                    const char*      event_date,
                    const char*      scope_name)
{
    if (!pool || user_id <= 0 || asset_id <= 0) {
        return -1;
    }
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, scope_name, &scope) != 0) {
        return -1;
    }
    if (balance_apply_delta_m_fx_at_dec(pool,
                                        asset_id,
                                        user_id,
                                        delta,
                                        decimal_zero(),
                                        event_date,
                                        source_type,
                                        expense_id,
                                        note) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (ledger_internal_invalidate_asset_snapshot_safe(pool, user_id, asset_id, event_date) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    return 0;
}

/**
 * @brief 在保存点内原子应用成对转账余额变动，并使双方快照失效
 *
 * from_delta 与 to_delta 由调用方按方向传入（如 apply 时为 -amount / +amount，
 * reverse 时相反）。两侧余额变动与双方快照失效作为一个整体提交；
 * 任一步失败即回滚，杜绝「单边账」。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param from_asset_id 转出资产 ID
 * @param to_asset_id   转入资产 ID
 * @param from_delta    转出方余额增量
 * @param to_delta      转入方余额增量
 * @param from_source   转出方审计来源
 * @param to_source     转入方审计来源
 * @param transfer_id   转账记录 ID
 * @param note          备注
 * @param event_date    业务日期（可 NULL）
 * @param scope_name    保存点名称
 * @return 0 成功；<0 任一步失败（已回滚）
 */
static int
apply_transfer_deltas(csilk_db_pool_t* pool,
                      int64_t          user_id,
                      int64_t          from_asset_id,
                      int64_t          to_asset_id,
                      money_t          from_delta,
                      money_t          to_delta,
                      const char*      from_source,
                      const char*      to_source,
                      int64_t          transfer_id,
                      const char*      note,
                      const char*      event_date,
                      const char*      scope_name)
{
    if (!pool || user_id <= 0 || from_asset_id <= 0 || to_asset_id <= 0) {
        return -1;
    }
    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, scope_name, &scope) != 0) {
        return -1;
    }
    if (balance_apply_delta_m_fx_at_dec(pool,
                                        from_asset_id,
                                        user_id,
                                        from_delta,
                                        decimal_zero(),
                                        event_date,
                                        from_source,
                                        transfer_id,
                                        note) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (balance_apply_delta_m_fx_at_dec(pool,
                                        to_asset_id,
                                        user_id,
                                        to_delta,
                                        decimal_zero(),
                                        event_date,
                                        to_source,
                                        transfer_id,
                                        note) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (ledger_internal_invalidate_asset_snapshot_safe(pool, user_id, from_asset_id, event_date) !=
            0 ||
        ledger_internal_invalidate_asset_snapshot_safe(pool, user_id, to_asset_id, event_date) !=
            0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    return 0;
}

/**
 * @brief 遗留的手工持仓回滚（仅在检查点重放不一致时使用）
 *
 * 触发场景：被回滚的交易是后续事件的依据（例如删除支撑某次卖出的买入），
 * 此时 ledger_rebuild_position_ex 的增量重放可能不一致，退回到本函数的
 * 有界手工回滚以维持既有回归行为。
 *
 * 处理步骤：
 * 1. 校验资产所有者权限与资产类型（仅 stock/fund/bond/crypto）；
 * 2. 将金额与手续费按业务时点汇率统一换算到资产币种（优先使用传入汇率，
 *    否则查历史汇率，失败再退到 exchange_rate_convert_m）；
 * 3. 买入回滚：份额与成本按「扣除买入总额(含费)」回退，卖空则归零；
 *    卖出回滚：份额加回，成本按卖出比例恢复（old_qty=0 时按 price*qty 估算）；
 * 4. 重算市值与差额，写回 assets.quantity/cost_basis/net_value，
 *    并通过 out_position_delta 输出需施加到余额的变动。
 *
 * @param pool               数据库连接池
 * @param user_id            调用方用户 ID
 * @param asset_id           资产 ID
 * @param type               "buy" 或 "sell"
 * @param amount             原交易金额
 * @param fee                原交易手续费
 * @param price              原成交单价
 * @param qty                原成交份额
 * @param cur                资产币种
 * @param fx_rate_to_cny     已 stamp 的汇率（<=0 时重新查询）
 * @param tx_date            业务日期
 * @param out_position_delta 输出持仓市值差额（可选）
 * @return 0 成功或无需处理；-1 权限/数据问题；-2 数据库更新失败
 */
static int
ledger_reverse_position_fallback(csilk_db_pool_t* pool,
                                 int64_t          user_id,
                                 int64_t          asset_id,
                                 const char*      type,
                                 money_t          amount,
                                 money_t          fee,
                                 price_t          price,
                                 quantity_t       qty,
                                 currency_t       cur,
                                 decimal_t        fx_rate_to_cny,
                                 const char*      tx_date,
                                 money_t*         out_position_delta)
{
    if (out_position_delta) {
        *out_position_delta = money_zero(cur);
    }
    int64_t pos_owner_id = user_id;
    bool    is_fifo = false;
    if (ledger_internal_resolve_asset_owner(
            pool, asset_id, user_id, true, &pos_owner_id, &is_fifo) != 0) {
        return 0;
    }

    char aid_str[32], uid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)pos_owner_id);
    csilk_json_t* pos = csilk_db_query_param_json(
        pool,
        "SELECT a.quantity, a.cost_basis, a.net_value, a.current_value, a.currency, a.cost_method, "
        "c.asset_type FROM assets a JOIN categories c ON a.category_id=c.id WHERE a.id=? AND "
        "a.user_id=?",
        (const char*[]){aid_str, uid_str, NULL});
    if (!pos || csilk_json_array_size(pos) == 0) {
        if (pos) {
            csilk_json_free(pos);
        }
        return 0;
    }
    const csilk_json_t* pr = csilk_json_array_get(pos, 0);
    const char*         atype = csilk_json_get_string(pr, "asset_type");
    if (!atype || (strcmp(atype, "stock") != 0 && strcmp(atype, "fund") != 0 &&
                   strcmp(atype, "bond") != 0 && strcmp(atype, "crypto") != 0)) {
        csilk_json_free(pos);
        return 0;
    }

    if (!currency_equals(amount.currency, cur)) {
        decimal_t d_src = decimal_zero();
        decimal_t d_tgt = decimal_zero();
        bool      ok_src = false;
        if (decimal_is_positive(fx_rate_to_cny)) {
            d_src = fx_rate_to_cny;
            ok_src = true;
        } else {
            ok_src = (exchange_rate_get_historical_or_latest_dec(
                          pool, amount.currency, tx_date, &d_src) == 0);
        }
        bool ok_tgt = (exchange_rate_get_historical_or_latest_dec(pool, cur, tx_date, &d_tgt) == 0);
        decimal_t f, prod, rounded;
        if (ok_src && ok_tgt && decimal_is_positive(d_src) && decimal_is_positive(d_tgt) &&
            decimal_div(d_src, d_tgt, 8, ROUND_HALF_UP, &f) == DECIMAL_OK &&
            decimal_mul(amount.amount, f, &prod) == DECIMAL_OK &&
            decimal_round(prod, (int32_t)currency_precision(cur), ROUND_HALF_UP, &rounded) ==
                DECIMAL_OK) {
            amount.amount = rounded;
            amount.currency = cur;
        } else {
            amount = exchange_rate_convert_m(amount, cur);
        }
    }
    if (!currency_equals(fee.currency, cur)) {
        decimal_t d_src = decimal_zero();
        decimal_t d_tgt = decimal_zero();
        bool      ok_src = false;
        if (decimal_is_positive(fx_rate_to_cny)) {
            d_src = fx_rate_to_cny;
            ok_src = true;
        } else {
            ok_src = (exchange_rate_get_historical_or_latest_dec(
                          pool, fee.currency, tx_date, &d_src) == 0);
        }
        bool ok_tgt = (exchange_rate_get_historical_or_latest_dec(pool, cur, tx_date, &d_tgt) == 0);
        decimal_t f, prod, rounded;
        if (ok_src && ok_tgt && decimal_is_positive(d_src) && decimal_is_positive(d_tgt) &&
            decimal_div(d_src, d_tgt, 8, ROUND_HALF_UP, &f) == DECIMAL_OK &&
            decimal_mul(fee.amount, f, &prod) == DECIMAL_OK &&
            decimal_round(prod, (int32_t)currency_precision(cur), ROUND_HALF_UP, &rounded) ==
                DECIMAL_OK) {
            fee.amount = rounded;
            fee.currency = cur;
        } else {
            fee = exchange_rate_convert_m(fee, cur);
        }
    }
    price = balance_convert_price_fx_at_dec(pool, price, cur, fx_rate_to_cny, tx_date);

    quantity_t old_qty = db_get_quantity(pr, "quantity");
    money_t    old_cost = db_get_money(pr, "cost_basis", cur);
    price_t    old_net = db_get_price(pr, "net_value", cur);
    money_t    old_current = db_get_money(pr, "current_value", cur);

    quantity_t new_qty;
    money_t    new_cost;
    price_t    new_net;

    if (strcmp(type, "buy") == 0) {
        if (quantity_cmp(old_qty, qty) > 0) {
            quantity_sub(old_qty, qty, &new_qty);
        } else {
            new_qty = quantity_zero();
        }
        money_t total_paid;
        money_add(amount, fee, &total_paid);
        if (money_cmp(old_cost, total_paid) > 0) {
            money_sub(old_cost, total_paid, &new_cost);
        } else {
            new_cost = money_zero(cur);
        }
        new_net = !quantity_is_zero(new_qty) ? old_net : price_zero(cur);
    } else if (strcmp(type, "sell") == 0) {
        quantity_add(old_qty, qty, &new_qty);
        money_t restored_cost;
        if (!quantity_is_zero(old_qty)) {
            decimal_t ratio;
            if (decimal_div(qty.units, old_qty.units, 12, ROUND_HALF_UP, &ratio) != DECIMAL_OK) {
                csilk_json_free(pos);
                return 0;
            }
            decimal_t rest_dec;
            decimal_mul(old_cost.amount, ratio, &rest_dec);
            uint8_t prec = currency_precision(cur);
            decimal_round(rest_dec, (int32_t)prec, ROUND_HALF_UP, &restored_cost.amount);
            restored_cost.currency = cur;
        } else {
            price_times_quantity(price, qty, &restored_cost);
        }
        money_add(old_cost, restored_cost, &new_cost);
        new_net = old_net;
    } else {
        csilk_json_free(pos);
        return -1;
    }

    money_t new_val;
    money_t delta_m;
    price_times_quantity(new_net, new_qty, &new_val);
    money_sub(new_val, old_current, &delta_m);

    if (out_position_delta) {
        *out_position_delta = delta_m;
    }

    char nq[64], nc[64], nv[64];
    quantity_to_string_fixed(new_qty, 8, nq, sizeof(nq));
    money_to_string(new_cost, nc, sizeof(nc));
    price_to_string_fixed(new_net, 8, nv, sizeof(nv));

    const char*   p[] = {nq, nc, nv, aid_str, uid_str, NULL};
    csilk_json_t* upd_res = csilk_db_query_param_json(
        pool,
        "UPDATE assets SET quantity=?, cost_basis=?, net_value=? WHERE id=? AND user_id=?",
        p);
    if (!upd_res) {
        csilk_json_free(pos);
        return -2;
    }
    csilk_json_free(upd_res);
    csilk_json_free(pos);
    return 0;
}

/**
 * @brief 逆向回滚已生效的交易（删除交易时调用）
 *
 * 在单个保存点内完成：
 * 1. 读取父交易原始字段（金额/费用/单价/份额/币种/汇率/日期）；
 * 2. 回滚所有手续费子记录并删除它们；
 * 3. 投资类交易：FIFO 买入删除对应 lot，随后调用 ledger_rebuild_position_ex
 *    重算持仓；若重放不一致则退到 ledger_reverse_position_fallback；
 * 4. 普通交易：按 tx_delta_m 的反向值回滚标的资产余额；
 * 5. 关联资金账户：按 compute_linked_delta 的反向值回滚；
 * 6. 使标的与关联资产自业务日期起的快照失效；
 * 7. 提交保存点；任一步失败整体回滚。
 *
 * 特殊处理：修复前的历史跨币种行可能把 fx_rate_to_cny 错误地写为 1.0，
 * 此处识别并清零，以便按业务日期重新解析历史汇率。
 *
 * @param pool    数据库连接池
 * @param user_id 用户 ID
 * @param tx_id   待回滚的交易主键 ID
 * @return 0 成功；<0 参数非法、交易不存在或任一步失败（已回滚）
 */
int
ledger_reverse_tx(csilk_db_pool_t* pool, int64_t user_id, int64_t tx_id)
{
    if (!pool || user_id <= 0 || tx_id <= 0) {
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_ledger_reverse_tx", &scope) != 0) {
        return -1;
    }

    csilk_json_t* old_arr = tx_get_old(pool, user_id, tx_id);
    if (!old_arr || csilk_json_array_size(old_arr) == 0) {
        if (old_arr) {
            csilk_json_free(old_arr);
        }
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    csilk_json_t* old_tx = csilk_json_array_get(old_arr, 0);

    int64_t     asset_id = (int64_t)db_get_int(old_tx, "asset_id");
    int64_t     linked_asset_id = (int64_t)db_get_int(old_tx, "linked_asset_id");
    const char* type = csilk_json_get_string(old_tx, "transaction_type");
    const char* cur_str = csilk_json_get_string(old_tx, "currency");
    currency_t  cur = currency_from_str(cur_str);

    money_t    amount = db_get_money(old_tx, "amount", cur);
    money_t    fee = db_get_money(old_tx, "fee", cur);
    price_t    price = db_get_price(old_tx, "price_per_unit", cur);
    quantity_t qty = db_get_quantity(old_tx, "quantity");

    decimal_t fx_rate = db_get_decimal(old_tx, "fx_rate_to_cny");
    if (!decimal_is_positive(fx_rate)) {
        fx_rate = decimal_zero();
    } else if (cur_str && cur_str[0] && strcasecmp(cur_str, "CNY") != 0 &&
               strcasecmp(cur_str, "RMB") != 0 && decimal_cmp(fx_rate, decimal_one()) == 0) {
        /* 修复前的历史行（如跨币种转账）曾把 fx_rate_to_cny 误存为 1.0；
         * 这里清零，以便回滚时按交易日期重新解析真实历史汇率。 */
        fx_rate = decimal_zero();
    }
    const char* rev_date = csilk_json_get_string(old_tx, "transaction_date");

    // 1. Query and reverse any fee children
    if (ledger_internal_reverse_fee_children(pool, user_id, tx_id, cur, fx_rate, rev_date) != 0) {
        goto fail_rollback;
    }

    // 2. Position / Asset balance rollback
    ledger_tx_type_t ltype = ledger_tx_type_from_str(type);
    bool             is_inv = ledger_tx_type_is_position_event(ltype);
    int64_t          pos_owner_id = user_id;
    bool             is_fifo = false;
    if (is_inv && ledger_internal_resolve_asset_owner(
                      pool, asset_id, user_id, true, &pos_owner_id, &is_fifo) != 0) {
        goto fail_rollback;
    }

    if (is_inv) {
        if (is_fifo &&
            (ltype == LEDGER_TX_BUY || ltype == LEDGER_TX_DRIP ||
             ltype == LEDGER_TX_STOCK_DIVIDEND) &&
            tx_lots_delete_by_buy_tx(pool, pos_owner_id, tx_id) != 0) {
            goto fail_rollback;
        }
        if (ledger_rebuild_position_ex(pool, user_id, asset_id, NULL, tx_id) != 0) {
            /* 当被回滚的交易是后续事件的依据时（如删除支撑某次卖出的买入），
             * 检查点重放可能不一致；退回遗留的有界手工回滚以保持回归行为。 */
            money_t fallback_delta = money_zero(cur);
            if (ledger_reverse_position_fallback(pool,
                                                 user_id,
                                                 asset_id,
                                                 type,
                                                 amount,
                                                 fee,
                                                 price,
                                                 qty,
                                                 cur,
                                                 fx_rate,
                                                 rev_date,
                                                 &fallback_delta) != 0) {
                goto fail_rollback;
            }
            if (!money_is_zero(fallback_delta) &&
                balance_apply_delta_m_fx_at_dec(pool,
                                                asset_id,
                                                user_id,
                                                fallback_delta,
                                                fx_rate,
                                                rev_date,
                                                "transaction_reversal",
                                                tx_id,
                                                "position rollback (manual fallback)") != 0) {
                goto fail_rollback;
            }
        }
    } else if (type && strcmp(type, "fee") == 0 && linked_asset_id > 0) {
        // 独立手续费仅从关联资金账户扣减，此处无需重复处理标的资产
    } else {
        money_t tdelta = tx_delta_m(type, amount, price, qty);
        if (!money_is_zero(tdelta)) {
            money_t rev_tdelta = money_neg(tdelta);
            if (balance_apply_delta_m_fx_at_dec(pool,
                                                asset_id,
                                                user_id,
                                                rev_tdelta,
                                                fx_rate,
                                                rev_date,
                                                "transaction_reversal",
                                                tx_id,
                                                "rollback") != 0) {
                goto fail_rollback;
            }
        }
    }

    // 3. Linked funding asset delta rollback
    if (linked_asset_id > 0) {
        ledger_tx_type_t ltype = ledger_tx_type_from_str(type);
        money_t          ldelta =
            money_neg(ledger_internal_compute_linked_delta(ltype, type, amount, price, qty));
        if (!money_is_zero(ldelta) && balance_apply_delta_m_fx_at_dec(pool,
                                                                       linked_asset_id,
                                                                       user_id,
                                                                       ldelta,
                                                                       fx_rate,
                                                                       rev_date,
                                                                       "transaction_linked_reversal",
                                                                       tx_id,
                                                                       "rollback") != 0) {
            goto fail_rollback;
        }
    }

    if (ledger_internal_invalidate_asset_snapshot_safe(pool, user_id, asset_id, rev_date) != 0 ||
        ledger_internal_invalidate_asset_snapshot_safe(pool, user_id, linked_asset_id, rev_date) !=
            0) {
        goto fail_rollback;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        goto fail_rollback;
    }
    csilk_json_free(old_arr);
    return 0;

fail_rollback:
    csilk_json_free(old_arr);
    db_tx_scope_rollback(pool, &scope);
    return -1;
}

/**
 * @brief 按指定业务日期记录日常收支并更新资产余额
 *
 * 收入时余额增加 amount，支出时减少 amount；同时使该日起的快照失效。
 *
 * @param pool        数据库连接池
 * @param user_id     用户 ID
 * @param asset_id    资产 ID
 * @param amount      收支金额（非负）
 * @param is_income   1=收入，0=支出
 * @param expense_id  收支记录 ID
 * @param note        备注
 * @param expense_date 业务日期（YYYY-MM-DD）
 * @return 0 成功；<0 失败
 */
int
ledger_apply_expense_dated(csilk_db_pool_t* pool,
                           int64_t          user_id,
                           int64_t          asset_id,
                           money_t          amount,
                           int              is_income,
                           int64_t          expense_id,
                           const char*      note,
                           const char*      expense_date)
{
    money_t delta = is_income ? amount : money_neg(amount);
    return apply_expense_delta(pool,
                               user_id,
                               asset_id,
                               delta,
                               "daily_expense",
                               expense_id,
                               note,
                               expense_date,
                               "mf_ledger_apply_exp");
}

/**
 * @brief 记录日常收支（业务日期取当天）
 *
 * 是 ledger_apply_expense_dated 的便利封装，expense_date 传 NULL。
 *
 * @param pool       数据库连接池
 * @param user_id    用户 ID
 * @param asset_id   资产 ID
 * @param amount     收支金额
 * @param is_income  1=收入，0=支出
 * @param expense_id 收支记录 ID
 * @param note       备注
 * @return 0 成功；<0 失败
 */
int
ledger_apply_expense(csilk_db_pool_t* pool,
                     int64_t          user_id,
                     int64_t          asset_id,
                     money_t          amount,
                     int              is_income,
                     int64_t          expense_id,
                     const char*      note)
{
    return ledger_apply_expense_dated(
        pool, user_id, asset_id, amount, is_income, expense_id, note, NULL);
}

/**
 * @brief 按指定业务日期回滚日常收支并更新资产余额
 *
 * 与 apply 方向相反：原收入则扣减、原支出则加回；同样使快照失效。
 *
 * @param pool         数据库连接池
 * @param user_id      用户 ID
 * @param asset_id     资产 ID
 * @param amount       原收支金额
 * @param is_income    原记录是否收入
 * @param expense_id   收支记录 ID
 * @param note         备注
 * @param expense_date 业务日期
 * @return 0 成功；<0 失败
 */
int
ledger_reverse_expense_dated(csilk_db_pool_t* pool,
                             int64_t          user_id,
                             int64_t          asset_id,
                             money_t          amount,
                             int              is_income,
                             int64_t          expense_id,
                             const char*      note,
                             const char*      expense_date)
{
    money_t delta = is_income ? money_neg(amount) : amount;
    return apply_expense_delta(pool,
                               user_id,
                               asset_id,
                               delta,
                               "daily_expense_reversal",
                               expense_id,
                               note,
                               expense_date,
                               "mf_ledger_reverse_exp");
}

/**
 * @brief 回滚日常收支（业务日期取当天）
 *
 * 是 ledger_reverse_expense_dated 的便利封装，expense_date 传 NULL。
 *
 * @param pool       数据库连接池
 * @param user_id    用户 ID
 * @param asset_id   资产 ID
 * @param amount     原收支金额
 * @param is_income  原记录是否收入
 * @param expense_id 收支记录 ID
 * @param note       备注
 * @return 0 成功；<0 失败
 */
int
ledger_reverse_expense(csilk_db_pool_t* pool,
                       int64_t          user_id,
                       int64_t          asset_id,
                       money_t          amount,
                       int              is_income,
                       int64_t          expense_id,
                       const char*      note)
{
    return ledger_reverse_expense_dated(
        pool, user_id, asset_id, amount, is_income, expense_id, note, NULL);
}

/**
 * @brief 按指定业务日期记录资产间调拨，原子更新双方余额
 *
 * 转出资产 -amount，转入资产 +amount；双方快照均从该日起失效。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param from_asset_id 转出资产 ID
 * @param to_asset_id   转入资产 ID
 * @param amount        调拨金额
 * @param transfer_id   转账记录 ID
 * @param note          备注
 * @param transfer_date 业务日期
 * @return 0 成功；<0 失败（已回滚）
 */
int
ledger_apply_transfer_dated(csilk_db_pool_t* pool,
                            int64_t          user_id,
                            int64_t          from_asset_id,
                            int64_t          to_asset_id,
                            money_t          amount,
                            int64_t          transfer_id,
                            const char*      note,
                            const char*      transfer_date)
{
    return apply_transfer_deltas(pool,
                                 user_id,
                                 from_asset_id,
                                 to_asset_id,
                                 money_neg(amount),
                                 amount,
                                 "transfer_out",
                                 "transfer_in",
                                 transfer_id,
                                 note,
                                 transfer_date,
                                 "mf_ledger_apply_transfer");
}

/**
 * @brief 记录资产间调拨（业务日期取当天）
 *
 * 是 ledger_apply_transfer_dated 的便利封装，transfer_date 传 NULL。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param from_asset_id 转出资产 ID
 * @param to_asset_id   转入资产 ID
 * @param amount        调拨金额
 * @param transfer_id   转账记录 ID
 * @param note          备注
 * @return 0 成功；<0 失败
 */
int
ledger_apply_transfer(csilk_db_pool_t* pool,
                      int64_t          user_id,
                      int64_t          from_asset_id,
                      int64_t          to_asset_id,
                      money_t          amount,
                      int64_t          transfer_id,
                      const char*      note)
{
    return ledger_apply_transfer_dated(
        pool, user_id, from_asset_id, to_asset_id, amount, transfer_id, note, NULL);
}

/**
 * @brief 回滚资产间调拨，原子恢复双方余额
 *
 * 方向与原调拨相反：转出方 +amount，转入方 -amount。
 * 注意本函数没有业务日期参数，快照失效使用当天日期。
 *
 * @param pool          数据库连接池
 * @param user_id       用户 ID
 * @param from_asset_id 原转出资产 ID
 * @param to_asset_id   原转入资产 ID
 * @param amount        原调拨金额
 * @param transfer_id   转账记录 ID
 * @param note          备注
 * @return 0 成功；<0 失败（已回滚）
 */
int
ledger_reverse_transfer_dated(csilk_db_pool_t* pool,
                              int64_t          user_id,
                              int64_t          from_asset_id,
                              int64_t          to_asset_id,
                              money_t          amount,
                              int64_t          transfer_id,
                              const char*      note,
                              const char*      transfer_date)
{
    return apply_transfer_deltas(pool,
                                 user_id,
                                 from_asset_id,
                                 to_asset_id,
                                 amount,
                                 money_neg(amount),
                                 "transfer_out_reversal",
                                 "transfer_in_reversal",
                                 transfer_id,
                                 note,
                                 transfer_date,
                                 "mf_ledger_reverse_transfer");
}

int
ledger_reverse_transfer(csilk_db_pool_t* pool,
                        int64_t          user_id,
                        int64_t          from_asset_id,
                        int64_t          to_asset_id,
                        money_t          amount,
                        int64_t          transfer_id,
                        const char*      note)
{
    return ledger_reverse_transfer_dated(
        pool, user_id, from_asset_id, to_asset_id, amount, transfer_id, note, NULL);
}
