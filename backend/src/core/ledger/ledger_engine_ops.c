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
 * @brief Apply or reverse a single daily expense balance delta inside a savepoint scope.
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
    if (balance_apply_delta_m(pool, asset_id, user_id, delta, source_type, expense_id, note) != 0) {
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
 * @brief Apply or reverse paired transfer deltas inside a savepoint scope.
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
    if (balance_apply_delta_m_fx_at(pool,
                                    from_asset_id,
                                    user_id,
                                    from_delta,
                                    0.0,
                                    event_date,
                                    from_source,
                                    transfer_id,
                                    note) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    if (balance_apply_delta_m_fx_at(
            pool, to_asset_id, user_id, to_delta, 0.0, event_date, to_source, transfer_id, note) !=
        0) {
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
 * @brief Legacy manual position rollback used only when checkpoint replay is
 *        inconsistent (e.g. removing a buy that supported a later sell).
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
                                 double           fx_rate_to_cny,
                                 const char*      tx_date,
                                 money_t*         out_position_delta)
{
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
        double src_r = fx_rate_to_cny > 0.0
                           ? fx_rate_to_cny
                           : exchange_rate_get_historical_or_latest(pool, amount.currency, tx_date);
        double tgt_r = exchange_rate_get_historical_or_latest(pool, cur, tx_date);
        if (src_r > 0.0 && tgt_r > 0.0) {
            decimal_t f, prod, rounded;
            if (decimal_from_double(src_r / tgt_r, 6, &f) == DECIMAL_OK &&
                decimal_mul(amount.amount, f, &prod) == DECIMAL_OK &&
                decimal_round(prod, (int32_t)currency_precision(cur), ROUND_HALF_UP, &rounded) ==
                    DECIMAL_OK) {
                amount.amount = rounded;
                amount.currency = cur;
            } else {
                amount = exchange_rate_convert_m(amount, cur);
            }
        } else {
            amount = exchange_rate_convert_m(amount, cur);
        }
    }
    if (!currency_equals(fee.currency, cur)) {
        double src_r = fx_rate_to_cny > 0.0
                           ? fx_rate_to_cny
                           : exchange_rate_get_historical_or_latest(pool, fee.currency, tx_date);
        double tgt_r = exchange_rate_get_historical_or_latest(pool, cur, tx_date);
        if (src_r > 0.0 && tgt_r > 0.0) {
            decimal_t f, prod, rounded;
            if (decimal_from_double(src_r / tgt_r, 6, &f) == DECIMAL_OK &&
                decimal_mul(fee.amount, f, &prod) == DECIMAL_OK &&
                decimal_round(prod, (int32_t)currency_precision(cur), ROUND_HALF_UP, &rounded) ==
                    DECIMAL_OK) {
                fee.amount = rounded;
                fee.currency = cur;
            } else {
                fee = exchange_rate_convert_m(fee, cur);
            }
        } else {
            fee = exchange_rate_convert_m(fee, cur);
        }
    }
    price = balance_convert_price_fx_at(pool, price, cur, fx_rate_to_cny, tx_date);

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
            decimal_div(qty.units, old_qty.units, 12, ROUND_HALF_UP, &ratio);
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
        return 0;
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

    double fx_rate = db_get_num(old_tx, "fx_rate_to_cny");
    if (!isfinite(fx_rate) || fx_rate <= 0.0) {
        fx_rate = 0.0;
    } else if (cur_str && cur_str[0] && strcasecmp(cur_str, "CNY") != 0 &&
               strcasecmp(cur_str, "RMB") != 0 && fabs(fx_rate - 1.0) < 1e-9) {
        /* Legacy pre-fix rows (e.g. cross-currency transfers) defaulted fx_rate_to_cny to 1.0;
         * clear to 0.0 so reversal resolves the historical rate for transaction_date. */
        fx_rate = 0.0;
    }
    const char* rev_date = csilk_json_get_string(old_tx, "transaction_date");

    // 1. Query and reverse any fee children
    if (ledger_internal_reverse_fee_children(pool, user_id, tx_id, cur, fx_rate, rev_date) != 0) {
        goto fail_rollback;
    }

    // 2. Position / Asset balance rollback
    bool    is_inv = (type && (strcmp(type, "buy") == 0 || strcmp(type, "sell") == 0));
    int64_t pos_owner_id = user_id;
    bool    is_fifo = false;
    if (is_inv && ledger_internal_resolve_asset_owner(
                      pool, asset_id, user_id, true, &pos_owner_id, &is_fifo) != 0) {
        goto fail_rollback;
    }

    if (is_inv) {
        if (is_fifo && strcmp(type, "buy") == 0) {
            tx_lots_delete_by_buy_tx(pool, pos_owner_id, tx_id);
        }
        if (ledger_rebuild_position_ex(pool, user_id, asset_id, NULL, tx_id) != 0) {
            /* Checkpoint replay can be inconsistent when the reversed
             * transaction supported later events (e.g. removing a buy that
             * covered a sell). Fall back to the legacy bounded rollback to
             * preserve the pinned regression behavior. */
            money_t fallback_delta;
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
                balance_apply_delta_m_fx_at(pool,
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
        // Standalone fee was debited from linked funding asset only
    } else {
        money_t tdelta = tx_delta_m(type, amount, price, qty);
        if (!money_is_zero(tdelta)) {
            money_t rev_tdelta = money_neg(tdelta);
            if (balance_apply_delta_m_fx_at(pool,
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
        if (!money_is_zero(ldelta) && balance_apply_delta_m_fx_at(pool,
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

int
ledger_reverse_transfer(csilk_db_pool_t* pool,
                        int64_t          user_id,
                        int64_t          from_asset_id,
                        int64_t          to_asset_id,
                        money_t          amount,
                        int64_t          transfer_id,
                        const char*      note)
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
                                 NULL,
                                 "mf_ledger_reverse_transfer");
}
