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
            (void)hooks.get_fx_historical_or_latest_dec(pool, cur, tx_date, &hist_dec);
        } else if (hooks.get_fx_historical_or_latest != NULL) {
            double hist = hooks.get_fx_historical_or_latest(pool, cur, tx_date);
            if (isfinite(hist) && hist > 0.0) {
                decimal_from_double(hist, 8, &hist_dec);
            }
        }

        if ((has_safe ||
             (decimal_is_positive(hist_dec) && decimal_cmp(hist_dec, decimal_one()) != 0)) &&
            decimal_is_positive(hist_dec)) {
            *out_rate = hist_dec;
            return true;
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
balance_convert_money_fx_checked(csilk_db_pool_t* pool,
                                 money_t          delta,
                                 currency_t       asset_cur,
                                 double           fx_rate_to_cny,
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
    if (isfinite(fx_rate_to_cny) && fx_rate_to_cny > 0.0) {
        if (decimal_from_double(fx_rate_to_cny, 8, &d_src) != DECIMAL_OK) {
            return -1;
        }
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
balance_convert_price_fx_checked(csilk_db_pool_t* pool,
                                 price_t          price,
                                 currency_t       asset_cur,
                                 double           fx_rate_to_cny,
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
    if (isfinite(fx_rate_to_cny) && fx_rate_to_cny > 0.0) {
        if (decimal_from_double(fx_rate_to_cny, 8, &d_src) != DECIMAL_OK) {
            return -1;
        }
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
