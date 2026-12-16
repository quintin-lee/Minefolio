#include "common/balance.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t    s_balance_hooks_lock = PTHREAD_MUTEX_INITIALIZER;
static mf_balance_hooks_t s_balance_hooks = {0};

void
balance_register_hooks(const mf_balance_hooks_t* hooks)
{
    pthread_mutex_lock(&s_balance_hooks_lock);
    if (!hooks) {
        memset(&s_balance_hooks, 0, sizeof(s_balance_hooks));
    } else {
        if (hooks->get_fx_to_cny_safe) {
            s_balance_hooks.get_fx_to_cny_safe = hooks->get_fx_to_cny_safe;
        }
        if (hooks->get_fx_to_cny_dec) {
            s_balance_hooks.get_fx_to_cny_dec = hooks->get_fx_to_cny_dec;
        }
        if (hooks->get_fx_historical_or_latest) {
            s_balance_hooks.get_fx_historical_or_latest = hooks->get_fx_historical_or_latest;
        }
        if (hooks->get_fx_historical_or_latest_dec) {
            s_balance_hooks.get_fx_historical_or_latest_dec = hooks->get_fx_historical_or_latest_dec;
        }
        if (hooks->calc_sell_position) {
            s_balance_hooks.calc_sell_position = hooks->calc_sell_position;
        }
        if (hooks->calc_sell_position_fifo) {
            s_balance_hooks.calc_sell_position_fifo = hooks->calc_sell_position_fifo;
        }
        if (hooks->rebuild_position_ex) {
            s_balance_hooks.rebuild_position_ex = hooks->rebuild_position_ex;
        }
        if (hooks->calc_split_position) {
            s_balance_hooks.calc_split_position = hooks->calc_split_position;
        }
        if (hooks->calc_stock_dividend_position) {
            s_balance_hooks.calc_stock_dividend_position = hooks->calc_stock_dividend_position;
        }
        if (hooks->calc_drip_position) {
            s_balance_hooks.calc_drip_position = hooks->calc_drip_position;
        }
    }
    pthread_mutex_unlock(&s_balance_hooks_lock);
}

#include "balance_internal.h"

int
balance_convert_money_fx_checked(csilk_db_pool_t* pool,
                                 money_t          delta,
                                 currency_t       asset_cur,
                                 decimal_t        fx_rate_to_cny,
                                 const char*      tx_date,
                                 money_t*         out_delta)
{
    return balance_convert_money_fx_checked_impl(
        pool, delta, asset_cur, fx_rate_to_cny, tx_date, out_delta);
}

int
balance_convert_price_fx_checked(csilk_db_pool_t* pool,
                                 price_t          price,
                                 currency_t       asset_cur,
                                 decimal_t        fx_rate_to_cny,
                                 const char*      tx_date,
                                 price_t*         out_price)
{
    return balance_convert_price_fx_checked_impl(
        pool, price, asset_cur, fx_rate_to_cny, tx_date, out_price);
}

static bool
balance_fx_double_to_dec(double r, decimal_t* out)
{
    if (isfinite(r) && r > 0.0) {
        return decimal_from_double(r, 8, out) == DECIMAL_OK;
    }
    *out = decimal_zero();
    return true;
}

price_t
balance_convert_price_fx_at_dec(csilk_db_pool_t* pool,
                                price_t          price,
                                currency_t       asset_cur,
                                decimal_t        fx_rate_to_cny,
                                const char*      tx_date)
{
    price_t out;
    if (balance_convert_price_fx_checked(pool, price, asset_cur, fx_rate_to_cny, tx_date, &out) ==
        0) {
        return out;
    }
    CSILK_LOG_W("balance_convert_price_fx_at: missing/invalid FX rate (%s -> %s)",
                currency_code(&price.currency),
                currency_code(&asset_cur));
    return price_zero(asset_cur);
}

price_t
balance_convert_price_fx_at(csilk_db_pool_t* pool,
                            price_t          price,
                            currency_t       asset_cur,
                            double           fx_rate_to_cny,
                            const char*      tx_date)
{
    decimal_t fx_dec = decimal_zero();
    if (!balance_fx_double_to_dec(fx_rate_to_cny, &fx_dec)) {
        CSILK_LOG_W("balance_convert_price_fx_at: invalid FX rate (%s -> %s)",
                    currency_code(&price.currency),
                    currency_code(&asset_cur));
        return price_zero(asset_cur);
    }
    return balance_convert_price_fx_at_dec(pool, price, asset_cur, fx_dec, tx_date);
}

price_t
balance_convert_price_fx(price_t price, currency_t asset_cur, double fx_rate_to_cny)
{
    return balance_convert_price_fx_at(NULL, price, asset_cur, fx_rate_to_cny, NULL);
}

int
balance_direction(const char* asset_type)
{
    if (!asset_type) {
        return 1;
    }
    if (strcmp(asset_type, "credit_card") == 0 || strcmp(asset_type, "loan") == 0 ||
        strcmp(asset_type, "other_liability") == 0) {
        return -1;
    }
    return 1;
}

int
is_investment_type(const char* atype)
{
    return atype && (strcmp(atype, "stock") == 0 || strcmp(atype, "fund") == 0 ||
                     strcmp(atype, "bond") == 0 || strcmp(atype, "crypto") == 0);
}

static int
balance_verify_asset_write(csilk_db_pool_t* pool,
                           int64_t          asset_id,
                           int64_t          asset_owner_uid,
                           int64_t          asset_ledger_id,
                           int64_t          user_id)
{
    if (asset_owner_uid == user_id) {
        return 0;
    }
    if (asset_ledger_id <= 0) {
        CSILK_LOG_W("balance: permission denied (asset_id=%lld, user_id=%lld)",
                    (long long)asset_id,
                    (long long)user_id);
        return -1;
    }
    char lid_str[32], user_id_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)asset_ledger_id);
    snprintf(user_id_str, sizeof(user_id_str), "%lld", (long long)user_id);
    const char*   mem_params[] = {lid_str, user_id_str, NULL};
    csilk_json_t* mem_row = csilk_db_query_param_json(
        pool, "SELECT role FROM ledger_members WHERE ledger_id=? AND user_id=?", mem_params);
    if (!mem_row || csilk_json_array_size(mem_row) == 0) {
        if (mem_row) {
            csilk_json_free(mem_row);
        }
        CSILK_LOG_W("balance: permission denied (user_id=%lld not in ledger_id=%lld)",
                    (long long)user_id,
                    (long long)asset_ledger_id);
        return -1;
    }
    const char* role = csilk_json_get_string(csilk_json_array_get(mem_row, 0), "role");
    int         can_write = (role && (strcmp(role, "owner") == 0 || strcmp(role, "editor") == 0));
    if (!can_write) {
        CSILK_LOG_W("balance: permission denied (user_id=%lld has role '%s')",
                    (long long)user_id,
                    role ? role : "unknown");
        csilk_json_free(mem_row);
        return -1;
    }
    csilk_json_free(mem_row);
    return 0;
}

static int
balance_apply_delta_m_impl(csilk_db_pool_t* pool,
                           int64_t          asset_id,
                           int64_t          user_id,
                           money_t          delta,
                           decimal_t        fx_rate_to_cny,
                           const char*      tx_date,
                           const char*      source_type,
                           int64_t          source_id,
                           const char*      note)
{
    if (!pool || asset_id <= 0 || user_id <= 0 || !source_type) {
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_balance_delta", &scope) != 0) {
        return -2;
    }

    // 1. 查询资产归属与类型（PG 下加 FOR UPDATE 行锁，并用 CAST AS TEXT 防科学计数法/浮点损失）
    csilk_json_t* row = balance_query_asset_for_update(pool, asset_id, false);
    if (!row) {
        db_tx_scope_rollback(pool, &scope);
        return -2;
    }
    if (csilk_json_array_size(row) == 0) {
        csilk_json_free(row);
        CSILK_LOG_W("balance_apply_delta: asset not found asset_id=%lld", (long long)asset_id);
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }
    const csilk_json_t* asset = csilk_json_array_get(row, 0);
    int64_t             asset_owner_uid = db_get_int(asset, "user_id");
    int64_t             asset_ledger_id = db_get_int(asset, "ledger_id");

    /* 鉴权：若调用者非资产创建人，则要求该资产属于某账本且调用者是该账本的 owner 或 editor */
    if (balance_verify_asset_write(pool, asset_id, asset_owner_uid, asset_ledger_id, user_id) !=
        0) {
        csilk_json_free(row);
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    const char* asset_type = csilk_json_get_string(asset, "asset_type");
    const char* asset_cur_str = csilk_json_get_string(asset, "currency");
    currency_t  asset_cur = currency_from_str(asset_cur_str);
    money_t     old_balance = db_get_money(asset, "current_value", asset_cur);

    /* Multi-currency normalization: convert delta to the asset's native currency if different */
    money_t target_delta;
    if (balance_convert_money_fx_checked(
            pool, delta, asset_cur, fx_rate_to_cny, tx_date, &target_delta) != 0) {
        csilk_json_free(row);
        CSILK_LOG_W("balance_apply_delta: failed cross-currency conversion (%s -> %s)",
                    currency_code(&delta.currency),
                    currency_code(&asset_cur));
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    // 2. Normalize delta (liability balance direction flip)
    money_t signed_delta = target_delta;
    if (balance_direction(asset_type) < 0) {
        signed_delta = money_neg(target_delta);
    }
    csilk_json_free(row);

    // 3. 在 C 层用定点数精确计算变动后余额并通过 typed API 落库（杜绝 SQLite 浮点加减与 double 强制转换）
    money_t balance_after;
    if (money_add(old_balance, signed_delta, &balance_after) != DECIMAL_OK) {
        db_tx_scope_rollback(pool, &scope);
        return -1;
    }

    char signed_delta_str[64], balance_after_str[64];
    money_to_string(signed_delta, signed_delta_str, sizeof(signed_delta_str));
    money_to_string(balance_after, balance_after_str, sizeof(balance_after_str));

    if (balance_update_current_value_typed(pool, asset_id, asset_owner_uid, balance_after_str) != 0) {
        CSILK_LOG_E("balance_apply_delta: failed to update balance asset_id=%lld",
                    (long long)asset_id);
        db_tx_scope_rollback(pool, &scope);
        return -2;
    }

    // 5. 写审计日志（typed SQL）
    if (balance_insert_audit_log_typed(pool,
                                       asset_id,
                                       user_id,
                                       signed_delta_str,
                                       balance_after_str,
                                       source_type,
                                       source_id,
                                       note) != 0) {
        CSILK_LOG_E("balance_apply_delta: failed to insert audit log asset_id=%lld",
                    (long long)asset_id);
        db_tx_scope_rollback(pool, &scope);
        return -2;
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        return -2;
    }

    return 0;
}

int
balance_apply_delta_m(csilk_db_pool_t* pool,
                      int64_t          asset_id,
                      int64_t          user_id,
                      money_t          delta,
                      const char*      source_type,
                      int64_t          source_id,
                      const char*      note)
{
    return balance_apply_delta_m_impl(
        pool, asset_id, user_id, delta, decimal_zero(), NULL, source_type, source_id, note);
}

int
balance_apply_delta_m_fx_at_dec(csilk_db_pool_t* pool,
                                int64_t          asset_id,
                                int64_t          user_id,
                                money_t          delta,
                                decimal_t        fx_rate_to_cny,
                                const char*      tx_date,
                                const char*      source_type,
                                int64_t          source_id,
                                const char*      note)
{
    return balance_apply_delta_m_impl(
        pool, asset_id, user_id, delta, fx_rate_to_cny, tx_date, source_type, source_id, note);
}

int
balance_apply_delta_m_fx_at(csilk_db_pool_t* pool,
                            int64_t          asset_id,
                            int64_t          user_id,
                            money_t          delta,
                            double           fx_rate_to_cny,
                            const char*      tx_date,
                            const char*      source_type,
                            int64_t          source_id,
                            const char*      note)
{
    decimal_t fx_dec = decimal_zero();
    if (!balance_fx_double_to_dec(fx_rate_to_cny, &fx_dec)) {
        return -1;
    }
    return balance_apply_delta_m_impl(
        pool, asset_id, user_id, delta, fx_dec, tx_date, source_type, source_id, note);
}

int
balance_apply_delta_m_fx(csilk_db_pool_t* pool,
                         int64_t          asset_id,
                         int64_t          user_id,
                         money_t          delta,
                         double           fx_rate_to_cny,
                         const char*      source_type,
                         int64_t          source_id,
                         const char*      note)
{
    return balance_apply_delta_m_fx_at(
        pool, asset_id, user_id, delta, fx_rate_to_cny, NULL, source_type, source_id, note);
}

int
balance_apply_delta(csilk_db_pool_t* pool,
                    int64_t          asset_id,
                    int64_t          user_id,
                    double           delta,
                    const char*      source_type,
                    int64_t          source_id,
                    const char*      note)
{
    char asset_id_str[32];
    snprintf(asset_id_str, sizeof(asset_id_str), "%lld", (long long)asset_id);
    csilk_json_t* r = csilk_db_query_param_json(
        pool, "SELECT currency FROM assets WHERE id=?", (const char*[]){asset_id_str, NULL});
    currency_t cur = CURRENCY_CNY;
    if (r && csilk_json_array_size(r) > 0) {
        const char* cstr = csilk_json_get_string(csilk_json_array_get(r, 0), "currency");
        cur = currency_from_str(cstr);
        csilk_json_free(r);
    } else if (r) {
        csilk_json_free(r);
    }

    money_t delta_m;
    if (money_from_double(delta, cur, &delta_m) != DECIMAL_OK) {
        return -1;
    }
    return balance_apply_delta_m(pool, asset_id, user_id, delta_m, source_type, source_id, note);
}

static bool
has_newer_valuation_event(csilk_db_pool_t* pool,
                          const char*      aid_str,
                          const char*      tx_date,
                          int64_t          tx_id)
{
    if (!pool || !tx_date || !tx_date[0]) {
        return false;
    }

    if (tx_id > 0) {
        char tid_str[32];
        snprintf(tid_str, sizeof(tid_str), "%lld", (long long)tx_id);
        csilk_json_t* r = csilk_db_query_param_json(
            pool,
            "SELECT 1 FROM transactions "
            "WHERE asset_id=? AND transaction_type IN "
            "('buy', 'sell', 'split', 'reverse_split', 'stock_dividend', 'drip') "
            "AND id != ? AND (transaction_date > ? OR (transaction_date = ? AND id > ?)) "
            "LIMIT 1",
            (const char*[]){aid_str, tid_str, tx_date, tx_date, tid_str, NULL});
        if (r) {
            size_t n = csilk_json_array_size(r);
            csilk_json_free(r);
            if (n > 0) {
                return true;
            }
        }
    } else {
        csilk_json_t* r = csilk_db_query_param_json(
            pool,
            "SELECT 1 FROM transactions "
            "WHERE asset_id=? AND transaction_type IN "
            "('buy', 'sell', 'split', 'reverse_split', 'stock_dividend', 'drip') "
            "AND transaction_date > ? LIMIT 1",
            (const char*[]){aid_str, tx_date, NULL});
        if (r) {
            size_t n = csilk_json_array_size(r);
            csilk_json_free(r);
            if (n > 0) {
                return true;
            }
        }
    }

    if (strlen(tx_date) >= 10) {
        char date10[11];
        memcpy(date10, tx_date, 10);
        date10[10] = '\0';
        csilk_json_t* r = csilk_db_query_param_json(
            pool,
            "SELECT 1 FROM asset_price_history WHERE asset_id=? AND price_date > ? LIMIT 1",
            (const char*[]){aid_str, date10, NULL});
        if (r) {
            size_t n = csilk_json_array_size(r);
            csilk_json_free(r);
            if (n > 0) {
                return true;
            }
        }
    }

    return false;
}

int
apply_position_fc_dated_dec(csilk_db_pool_t* pool,
                            int64_t          asset_id,
                            int64_t          user_id,
                            const char*      type,
                            money_t          amount,
                            money_t          fee,
                            price_t          price,
                            quantity_t       qty,
                            decimal_t        fx_rate_to_cny,
                            const char*      tx_date,
                            int64_t          tx_id,
                            money_t*         out_position_delta)
{
    if (!pool || asset_id <= 0 || user_id <= 0 || !type) {
        return -1;
    }
    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    csilk_json_t* pos = balance_query_asset_for_update(pool, asset_id, true);
    if (!pos || csilk_json_array_size(pos) == 0) {
        if (pos) {
            csilk_json_free(pos);
        }
        return -1;
    }
    const csilk_json_t* pr = csilk_json_array_get(pos, 0);
    int64_t             asset_owner_uid = db_get_int(pr, "user_id");
    int64_t             asset_ledger_id = db_get_int(pr, "ledger_id");
    if (balance_verify_asset_write(pool, asset_id, asset_owner_uid, asset_ledger_id, user_id) !=
        0) {
        csilk_json_free(pos);
        return -1;
    }
    const char* atype = csilk_json_get_string(pr, "asset_type");
    if (!is_investment_type(atype)) {
        csilk_json_free(pos);
        return -1;
    }

    const char* cur_str = csilk_json_get_string(pr, "currency");
    currency_t  cur = currency_from_str(cur_str);

    /* Normalize amount, fee, and price to the asset's native currency */
    if (balance_convert_money_fx_checked(pool, amount, cur, fx_rate_to_cny, tx_date, &amount) !=
            0 ||
        balance_convert_money_fx_checked(pool, fee, cur, fx_rate_to_cny, tx_date, &fee) != 0 ||
        balance_convert_price_fx_checked(pool, price, cur, fx_rate_to_cny, tx_date, &price) != 0) {
        csilk_json_free(pos);
        CSILK_LOG_W("apply_position: cross-currency conversion failed asset_id=%lld",
                    (long long)asset_id);
        return -1;
    }

    quantity_t old_qty = db_get_quantity(pr, "quantity");
    money_t    old_cost = db_get_money(pr, "cost_basis", cur);
    price_t    old_net = db_get_price(pr, "net_value", cur);
    money_t    old_current = db_get_money(pr, "current_value", cur);

    quantity_t new_qty;
    money_t    new_cost;
    price_t    new_net;

    if (strcmp(type, "buy") == 0) {
        money_t eff_amt = amount;
        if (money_is_zero(eff_amt) && decimal_is_positive(price.unit_price)) {
            if (price_times_quantity(price, qty, &eff_amt) != DECIMAL_OK) {
                csilk_json_free(pos);
                return -1;
            }
        }
        money_t tmp;
        if (quantity_add(old_qty, qty, &new_qty) != DECIMAL_OK ||
            money_add(old_cost, eff_amt, &tmp) != DECIMAL_OK ||
            money_add(tmp, fee, &new_cost) != DECIMAL_OK) {
            csilk_json_free(pos);
            CSILK_LOG_W("apply_position: buy arithmetic overflow asset_id=%lld",
                        (long long)asset_id);
            return -1;
        }
        /* 历史补录买单：若已有更新日期的交易或收盘估值行情，且当前 net_value 有效，
         * 则保留当前 net_value，避免历史成交价覆盖现行净值与市值。 */
        if (decimal_is_positive(old_net.unit_price) &&
            has_newer_valuation_event(pool, aid_str, tx_date, tx_id)) {
            new_net = old_net;
        } else {
            new_net = price;
        }
    } else if (strcmp(type, "sell") == 0) {
        const char*        cost_method = csilk_json_get_string(pr, "cost_method");
        money_t            cost_red, trade_pnl;
        mf_balance_hooks_t hooks = balance_get_hooks();
        if (cost_method && strcmp(cost_method, "fifo") == 0) {
            if (!hooks.calc_sell_position_fifo || hooks.calc_sell_position_fifo(pool,
                                                                                asset_owner_uid,
                                                                                asset_id,
                                                                                qty,
                                                                                price,
                                                                                fee,
                                                                                &new_qty,
                                                                                &new_cost,
                                                                                &cost_red,
                                                                                &trade_pnl) != 0) {
                csilk_json_free(pos);
                CSILK_LOG_W("apply_position: fifo sell calculation failed asset_id=%lld",
                            (long long)asset_id);
                return -1;
            }
        } else {
            if (!hooks.calc_sell_position || hooks.calc_sell_position(old_qty,
                                                                      old_cost,
                                                                      qty,
                                                                      price,
                                                                      fee,
                                                                      &new_qty,
                                                                      &new_cost,
                                                                      &cost_red,
                                                                      &trade_pnl) != 0) {
                csilk_json_free(pos);
                CSILK_LOG_W("apply_position: sell calculation failed asset_id=%lld",
                            (long long)asset_id);
                return -1;
            }
        }
        new_net = old_net;
    } else {
        mf_balance_hooks_t hooks = balance_get_hooks();
        int                handled = 0;
        bool               newer_val =
            (strcmp(type, "drip") == 0) && has_newer_valuation_event(pool, aid_str, tx_date, tx_id);
        if (balance_apply_corporate_action_hook(&hooks,
                                                type,
                                                old_qty,
                                                old_cost,
                                                old_net,
                                                amount,
                                                fee,
                                                price,
                                                qty,
                                                newer_val,
                                                &new_qty,
                                                &new_cost,
                                                &new_net,
                                                &handled) != 0) {
            csilk_json_free(pos);
            CSILK_LOG_W("apply_position: corporate action %s failed asset_id=%lld",
                        type,
                        (long long)asset_id);
            return -1;
        }
        if (!handled) {
            csilk_json_free(pos);
            return 0;
        }
    }

    money_t new_val;
    money_t delta_m;
    if (price_times_quantity(new_net, new_qty, &new_val) != DECIMAL_OK ||
        money_sub(new_val, old_current, &delta_m) != DECIMAL_OK) {
        csilk_json_free(pos);
        CSILK_LOG_W("apply_position: market value arithmetic failed asset_id=%lld",
                    (long long)asset_id);
        return -1;
    }

    if (out_position_delta) {
        *out_position_delta = delta_m;
    }

    char nq[64], nc[64], nv[64];
    quantity_to_string_fixed(new_qty, 8, nq, sizeof(nq));
    money_to_string(new_cost, nc, sizeof(nc));
    price_to_string_fixed(new_net, 8, nv, sizeof(nv));

    if (balance_update_position_typed(pool, asset_id, asset_owner_uid, nq, nc, nv) != 0) {
        csilk_json_free(pos);
        return -2;
    }
    csilk_json_free(pos);
    return 0;
}

int
apply_position_fc_dated(csilk_db_pool_t* pool,
                        int64_t          asset_id,
                        int64_t          user_id,
                        const char*      type,
                        money_t          amount,
                        money_t          fee,
                        price_t          price,
                        quantity_t       qty,
                        double           fx_rate_to_cny,
                        const char*      tx_date,
                        int64_t          tx_id,
                        money_t*         out_position_delta)
{
    decimal_t fx_dec = decimal_zero();
    if (!balance_fx_double_to_dec(fx_rate_to_cny, &fx_dec)) {
        return -1;
    }
    return apply_position_fc_dated_dec(
        pool, asset_id, user_id, type, amount, fee, price, qty, fx_dec, tx_date, tx_id, out_position_delta);
}

int
apply_position_fc(csilk_db_pool_t* pool,
                  int64_t          asset_id,
                  int64_t          user_id,
                  const char*      type,
                  money_t          amount,
                  money_t          fee,
                  price_t          price,
                  quantity_t       qty,
                  double           fx_rate_to_cny,
                  money_t*         out_position_delta)
{
    return apply_position_fc_dated(pool,
                                   asset_id,
                                   user_id,
                                   type,
                                   amount,
                                   fee,
                                   price,
                                   qty,
                                   fx_rate_to_cny,
                                   NULL,
                                   0,
                                   out_position_delta);
}

int
apply_position(csilk_db_pool_t* pool,
               int64_t          asset_id,
               int64_t          user_id,
               const char*      type,
               double           amount,
               double           fee,
               double           price,
               double           qty,
               double*          out_position_delta)
{
    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    csilk_json_t* pos_cur = csilk_db_query_param_json(
        pool, "SELECT currency FROM assets WHERE id=?", (const char*[]){aid_str, NULL});
    currency_t cur = CURRENCY_CNY;
    if (pos_cur && csilk_json_array_size(pos_cur) > 0) {
        const char* cstr = csilk_json_get_string(csilk_json_array_get(pos_cur, 0), "currency");
        cur = currency_from_str(cstr);
        csilk_json_free(pos_cur);
    } else if (pos_cur) {
        csilk_json_free(pos_cur);
    }

    money_t    amount_m, fee_m, delta_m;
    price_t    price_p;
    quantity_t qty_q;

    if (money_from_double(amount, cur, &amount_m) != DECIMAL_OK ||
        money_from_double(fee, cur, &fee_m) != DECIMAL_OK ||
        price_from_double(price, 8, cur, &price_p) != DECIMAL_OK ||
        quantity_from_double(qty, 8, &qty_q) != DECIMAL_OK) {
        return -1;
    }

    int rc = apply_position_fc(
        pool, asset_id, user_id, type, amount_m, fee_m, price_p, qty_q, 0.0, &delta_m);
    if (rc == 0 && out_position_delta) {
        *out_position_delta = money_to_double(delta_m);
    }
    return rc;
}

int
rollback_position_fc(csilk_db_pool_t* pool,
                     int64_t          asset_id,
                     int64_t          user_id,
                     int64_t          exclude_tx_id,
                     money_t*         out_position_delta)
{
    if (!pool || asset_id <= 0 || user_id <= 0) {
        return -1;
    }

    mf_balance_hooks_t hooks = balance_get_hooks();
    if (!hooks.rebuild_position_ex) {
        CSILK_LOG_E("rollback_position_fc: rebuild_position_ex hook not registered");
        return -1;
    }

    currency_t rebuilt_cur = CURRENCY_CNY;
    int        rc = hooks.rebuild_position_ex(pool, user_id, asset_id, exclude_tx_id, &rebuilt_cur);
    if (rc != 0) {
        return rc;
    }

    if (out_position_delta) {
        *out_position_delta = money_zero(rebuilt_cur);
    }
    return 0;
}

int
rollback_position(csilk_db_pool_t* pool,
                  int64_t          asset_id,
                  int64_t          user_id,
                  int64_t          exclude_tx_id,
                  double*          out_position_delta)
{
    money_t delta_m;
    int     rc = rollback_position_fc(pool, asset_id, user_id, exclude_tx_id, &delta_m);
    if (rc == 0 && out_position_delta) {
        *out_position_delta = money_to_double(delta_m);
    }
    return rc;
}
