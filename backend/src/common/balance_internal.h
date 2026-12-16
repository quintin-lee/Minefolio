#pragma once

static mf_balance_hooks_t
balance_get_hooks(void)
{
    pthread_mutex_lock(&s_balance_hooks_lock);
    mf_balance_hooks_t copy = s_balance_hooks;
    pthread_mutex_unlock(&s_balance_hooks_lock);
    return copy;
}

static bool
resolve_currency_to_cny_dec_strict(csilk_db_pool_t* pool,
                                   currency_t       cur,
                                   const char*      tx_date,
                                   decimal_t*       out_rate)
{
    if (!out_rate) {
        return false;
    }
    const char* code = currency_code(&cur);
    if (!code || !code[0]) {
        return false;
    }
    if (strcmp(code, "CNY") == 0 || strcmp(code, "RMB") == 0) {
        *out_rate = decimal_one();
        return true;
    }

    mf_balance_hooks_t hooks = balance_get_hooks();
    if (pool && tx_date && tx_date[0]) {
        /* 先校验是否确有历史记录或属于已注册合法币种，杜绝未知币种代码悄然按 1.0 折算 */
        decimal_t safe_dec = decimal_zero();
        bool      has_safe = false;
        if (hooks.get_fx_to_cny_dec != NULL && hooks.get_fx_to_cny_dec(code, &safe_dec) == 0) {
            has_safe = true;
        } else if (hooks.get_fx_to_cny_safe != NULL) {
            double safe_live = 0.0;
            if (hooks.get_fx_to_cny_safe(code, &safe_live) == 0) {
                has_safe = true;
            }
        }

        decimal_t hist_dec = decimal_zero();
        if (hooks.get_fx_historical_or_latest_dec != NULL) {
            if (hooks.get_fx_historical_or_latest_dec(pool, cur, tx_date, &hist_dec) == 0 &&
                decimal_is_positive(hist_dec)) {
                *out_rate = hist_dec;
                return true;
            }
            return false;
        } else if (hooks.get_fx_historical_or_latest != NULL) {
            double hist = hooks.get_fx_historical_or_latest(pool, cur, tx_date);
            if (isfinite(hist) && hist > 0.0 &&
                decimal_from_double(hist, 8, &hist_dec) == DECIMAL_OK &&
                (has_safe || decimal_cmp(hist_dec, decimal_one()) != 0) &&
                decimal_is_positive(hist_dec)) {
                *out_rate = hist_dec;
                return true;
            }
        }
        return false;
    }

    if (hooks.get_fx_to_cny_dec != NULL) {
        decimal_t known_dec = decimal_zero();
        if (hooks.get_fx_to_cny_dec(code, &known_dec) == 0 && decimal_is_positive(known_dec)) {
            *out_rate = known_dec;
            return true;
        }
        return false;
    }

    double known_rate = 0.0;
    if (hooks.get_fx_to_cny_safe && hooks.get_fx_to_cny_safe(code, &known_rate) == 0 &&
        isfinite(known_rate) && known_rate > 0.0 &&
        decimal_from_double(known_rate, 8, out_rate) == DECIMAL_OK) {
        return true;
    }
    return false;
}

/**
 * @brief 将金额折算到资产本币；跨币种时优先使用交易日期对应历史汇率。
 *
 * 当源/目标汇率缺失或 <= 0、或定点运算溢出时严格返回 -1，不再静默按 1:1 放行或篡改币种标签。
 */
static int
balance_convert_money_fx_checked_impl(csilk_db_pool_t* pool,
                                      money_t          delta,
                                      currency_t       asset_cur,
                                      decimal_t        fx_rate_to_cny,
                                      const char*      tx_date,
                                      money_t*         out_delta)
{
    if (!out_delta) {
        return -1;
    }
    if (currency_equals(delta.currency, asset_cur)) {
        *out_delta = delta;
        return 0;
    }

    decimal_t d_src = decimal_zero();
    if (decimal_is_positive(fx_rate_to_cny)) {
        d_src = fx_rate_to_cny;
    } else if (!resolve_currency_to_cny_dec_strict(pool, delta.currency, tx_date, &d_src)) {
        return -1;
    }

    decimal_t d_tgt = decimal_zero();
    if (!resolve_currency_to_cny_dec_strict(pool, asset_cur, tx_date, &d_tgt)) {
        return -1;
    }

    decimal_t f, prod;
    money_t   out;
    if (!decimal_is_positive(d_src) || !decimal_is_positive(d_tgt) ||
        decimal_div(d_src, d_tgt, 8, ROUND_HALF_UP, &f) != DECIMAL_OK || !decimal_is_positive(f) ||
        decimal_mul(delta.amount, f, &prod) != DECIMAL_OK ||
        decimal_round(prod, (int32_t)currency_precision(asset_cur), ROUND_HALF_UP, &out.amount) !=
            DECIMAL_OK) {
        return -1;
    }
    out.currency = asset_cur;
    *out_delta = out;
    return 0;
}

static int
balance_convert_price_fx_checked_impl(csilk_db_pool_t* pool,
                                      price_t          price,
                                      currency_t       asset_cur,
                                      decimal_t        fx_rate_to_cny,
                                      const char*      tx_date,
                                      price_t*         out_price)
{
    if (!out_price) {
        return -1;
    }
    if (currency_equals(price.currency, asset_cur)) {
        *out_price = price;
        return 0;
    }

    decimal_t d_src = decimal_zero();
    if (decimal_is_positive(fx_rate_to_cny)) {
        d_src = fx_rate_to_cny;
    } else if (!resolve_currency_to_cny_dec_strict(pool, price.currency, tx_date, &d_src)) {
        return -1;
    }

    decimal_t d_tgt = decimal_zero();
    if (!resolve_currency_to_cny_dec_strict(pool, asset_cur, tx_date, &d_tgt)) {
        return -1;
    }

    decimal_t f, prod, rounded;
    if (!decimal_is_positive(d_src) || !decimal_is_positive(d_tgt) ||
        decimal_div(d_src, d_tgt, 8, ROUND_HALF_UP, &f) != DECIMAL_OK || !decimal_is_positive(f) ||
        decimal_mul(price.unit_price, f, &prod) != DECIMAL_OK ||
        decimal_round(prod, 8, ROUND_HALF_UP, &rounded) != DECIMAL_OK) {
        return -1;
    }
    *out_price = price_from_decimal(rounded, asset_cur);
    return 0;
}

static csilk_json_t*
balance_query_asset_for_update(csilk_db_pool_t* pool, int64_t asset_id, bool include_pos)
{
    const char* sql =
        include_pos
            ? (db_is_postgres()
                   ? "SELECT CAST(a.quantity AS TEXT) AS quantity, "
                     "CAST(a.cost_basis AS TEXT) AS cost_basis, "
                     "CAST(a.net_value AS TEXT) AS net_value, "
                     "CAST(a.current_value AS TEXT) AS current_value, "
                     "a.currency, a.cost_method, a.user_id, a.ledger_id, c.asset_type "
                     "FROM assets a JOIN categories c ON a.category_id=c.id WHERE a.id=? "
                     "FOR UPDATE OF a"
                   : "SELECT CAST(a.quantity AS TEXT) AS quantity, "
                     "CAST(a.cost_basis AS TEXT) AS cost_basis, "
                     "CAST(a.net_value AS TEXT) AS net_value, "
                     "CAST(a.current_value AS TEXT) AS current_value, "
                     "a.currency, a.cost_method, a.user_id, a.ledger_id, c.asset_type "
                     "FROM assets a JOIN categories c ON a.category_id=c.id WHERE a.id=?")
            : (db_is_postgres()
                   ? "SELECT CAST(a.current_value AS TEXT) AS current_value, "
                     "a.currency, a.ledger_id, a.user_id, c.asset_type "
                     "FROM assets a JOIN categories c ON a.category_id = c.id WHERE a.id=? "
                     "FOR UPDATE OF a"
                   : "SELECT CAST(a.current_value AS TEXT) AS current_value, "
                     "a.currency, a.ledger_id, a.user_id, c.asset_type "
                     "FROM assets a JOIN categories c ON a.category_id = c.id WHERE a.id=?");
    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        csilk_db_params_end(),
    };
    return csilk_db_query_param_json_typed(pool, sql, params);
}

static int
balance_update_current_value_typed(csilk_db_pool_t* pool,
                                   int64_t          asset_id,
                                   int64_t          owner_uid,
                                   const char*      balance_after_str)
{
    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = balance_after_str},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = owner_uid},
        csilk_db_params_end(),
    };
    csilk_json_t* res = csilk_db_query_param_json_typed(
        pool,
        "UPDATE assets SET current_value = ?, updated_at = CURRENT_TIMESTAMP "
        "WHERE id = ? AND user_id = ? RETURNING id",
        params);
    if (!res) {
        return -1;
    }
    int ok = csilk_json_array_size(res) > 0 ? 0 : -1;
    csilk_json_free(res);
    return ok;
}

static int
balance_insert_audit_log_typed(csilk_db_pool_t* pool,
                               int64_t          asset_id,
                               int64_t          user_id,
                               const char*      signed_delta_str,
                               const char*      balance_after_str,
                               const char*      source_type,
                               int64_t          source_id,
                               const char*      note)
{
    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = signed_delta_str},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = balance_after_str},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = source_type},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = source_id},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = note ? note : ""},
        csilk_db_params_end(),
    };
    return csilk_db_exec_param_typed(pool,
                                     "INSERT INTO asset_balance_logs (asset_id, user_id, delta, "
                                     "balance_after, source_type, source_id, note) "
                                     "VALUES (?, ?, ?, ?, ?, ?, ?)",
                                     params);
}

static int
balance_update_position_typed(csilk_db_pool_t* pool,
                              int64_t          asset_id,
                              int64_t          owner_uid,
                              const char*      qty_str,
                              const char*      cost_str,
                              const char*      nv_str)
{
    const csilk_db_param_t params[] = {
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = qty_str},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = cost_str},
        {.kind = CSILK_DB_PARAM_TEXT,  .text_val = nv_str},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_id},
        {.kind = CSILK_DB_PARAM_INT64, .int64_val = owner_uid},
        csilk_db_params_end(),
    };
    return csilk_db_exec_param_typed(
        pool,
        "UPDATE assets SET quantity=?, cost_basis=?, net_value=? WHERE id=? AND user_id=?",
        params);
}

static int
balance_verify_asset_write_impl(csilk_db_pool_t* pool,
                                int64_t          asset_id,
                                int64_t          asset_owner_uid,
                                int64_t          asset_ledger_id,
                                int64_t          user_id)
{
    if (asset_ledger_id > 0) {
        const csilk_db_param_t lparams[] = {
            {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_ledger_id},
            csilk_db_params_end(),
        };
        csilk_json_t* lrow = csilk_db_query_param_json_typed(
            pool, "SELECT owner_id FROM ledgers WHERE id=?", lparams);
        if (!lrow) {
            return -1;
        }
        if (csilk_json_array_size(lrow) > 0) {
            int64_t ledger_owner_id = db_get_int(csilk_json_array_get(lrow, 0), "owner_id");
            csilk_json_free(lrow);
            if (ledger_owner_id == user_id) {
                return 0;
            }
            const csilk_db_param_t mparams[] = {
                {.kind = CSILK_DB_PARAM_INT64, .int64_val = asset_ledger_id},
                {.kind = CSILK_DB_PARAM_INT64, .int64_val = user_id},
                csilk_db_params_end(),
            };
            csilk_json_t* mem_row = csilk_db_query_param_json_typed(
                pool, "SELECT role FROM ledger_members WHERE ledger_id=? AND user_id=?", mparams);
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
            int can_write = (role && (strcmp(role, "owner") == 0 || strcmp(role, "editor") == 0));
            if (!can_write) {
                CSILK_LOG_W("balance: permission denied (user_id=%lld has role '%s')",
                            (long long)user_id,
                            role ? role : "unknown");
            }
            csilk_json_free(mem_row);
            return can_write ? 0 : -1;
        }
        csilk_json_free(lrow);
    }

    if (asset_owner_uid == user_id) {
        return 0;
    }
    CSILK_LOG_W("balance: permission denied (asset_id=%lld, user_id=%lld)",
                (long long)asset_id,
                (long long)user_id);
    return -1;
}

static int
balance_apply_corporate_action_hook(const mf_balance_hooks_t* hooks,
                                    const char*               type,
                                    quantity_t                old_qty,
                                    money_t                   old_cost,
                                    price_t                   old_net,
                                    money_t                   amount,
                                    money_t                   fee,
                                    price_t                   price,
                                    quantity_t                qty,
                                    bool                      has_newer_val,
                                    quantity_t*               new_qty,
                                    money_t*                  new_cost,
                                    price_t*                  new_net,
                                    int*                      out_handled)
{
    *out_handled = 0;
    if (strcmp(type, "split") == 0 || strcmp(type, "reverse_split") == 0) {
        *out_handled = 1;
        bool is_rev = (strcmp(type, "reverse_split") == 0);
        if (!hooks->calc_split_position ||
            hooks->calc_split_position(
                old_qty, old_cost, old_net, qty.units, is_rev, new_qty, new_cost, new_net) != 0) {
            return -1;
        }
        return 0;
    }
    if (strcmp(type, "stock_dividend") == 0) {
        *out_handled = 1;
        if (!hooks->calc_stock_dividend_position ||
            hooks->calc_stock_dividend_position(
                old_qty, old_cost, old_net, qty, new_qty, new_cost, new_net) != 0) {
            return -1;
        }
        if (!decimal_is_positive(new_net->unit_price) && decimal_is_positive(price.unit_price)) {
            *new_net = price;
        }
        return 0;
    }
    if (strcmp(type, "drip") == 0) {
        *out_handled = 1;
        if (!hooks->calc_drip_position ||
            hooks->calc_drip_position(
                old_qty, old_cost, qty, price, amount, fee, new_qty, new_cost) != 0) {
            return -1;
        }
        *new_net = (decimal_is_positive(old_net.unit_price) && has_newer_val) ? old_net : price;
        return 0;
    }
    return 0;
}
