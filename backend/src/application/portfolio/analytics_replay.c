#include "application/portfolio/analytics_usecase_internal.h"
#include "core/financial/analytics.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "common/db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

currency_t
analytics_parse_cur_or_cny(const char* s)
{
    if (!s || !s[0]) {
        return CURRENCY_CNY;
    }
    currency_t c = currency_from_str(s);
    return currency_is_valid(c) ? c : CURRENCY_CNY;
}

void
analytics_copy_ymd10(const char* src, char out[16])
{
    out[0] = '\0';
    if (!src || strlen(src) < 10) {
        return;
    }
    if (src[4] != '-' || src[7] != '-') {
        return;
    }
    memcpy(out, src, 10);
    out[10] = '\0';
}

void
analytics_resolve_today_ymd(char out[16])
{
    time_t    now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(out, 16, "%Y-%m-%d", &tm_now);
}

bool
analytics_is_supported_tx_type(const char* tp)
{
    if (!tp || !tp[0]) {
        return false;
    }
    return (strcmp(tp, "buy") == 0 || strcmp(tp, "sell") == 0 || strcmp(tp, "income") == 0 ||
            strcmp(tp, "dividend") == 0 || strcmp(tp, "interest") == 0 ||
            strcmp(tp, "split") == 0 || strcmp(tp, "reverse_split") == 0 ||
            strcmp(tp, "stock_dividend") == 0 || strcmp(tp, "drip") == 0);
}

int
analytics_cmp_tx_rec(const void* a, const void* b)
{
    const analytics_tx_rec_t* ta = (const analytics_tx_rec_t*)a;
    const analytics_tx_rec_t* tb = (const analytics_tx_rec_t*)b;
    int                       dc = strcmp(ta->date, tb->date);
    if (dc != 0) {
        return dc;
    }
    if (ta->asset_id != tb->asset_id) {
        return ta->asset_id < tb->asset_id ? -1 : 1;
    }
    return 0;
}

int
analytics_cmp_bench_bar(const void* a, const void* b)
{
    const mf_analytics_benchmark_bar_t* ba = (const mf_analytics_benchmark_bar_t*)a;
    const mf_analytics_benchmark_bar_t* bb = (const mf_analytics_benchmark_bar_t*)b;
    return strcmp(ba->date, bb->date);
}

void
analytics_fx_cache_init(analytics_fx_cache_t* cache, csilk_db_pool_t* pool, size_t n_days)
{
    memset(cache, 0, sizeof(*cache));
    cache->pool   = pool;
    cache->n_days = n_days > 0 ? n_days : 1;
}

void
analytics_fx_cache_free(analytics_fx_cache_t* cache)
{
    for (size_t i = 0; i < cache->count; i++) {
        free(cache->entries[i].loaded);
        free(cache->entries[i].to_cny);
    }
    free(cache->entries);
    memset(cache, 0, sizeof(*cache));
}

static decimal_t
fx_cache_rate_to_cny(analytics_fx_cache_t* cache,
                     currency_t            cur,
                     size_t                day_idx,
                     const char*           date_str)
{
    if (currency_equals(cur, CURRENCY_CNY) || strcasecmp(currency_code(&cur), "RMB") == 0) {
        return decimal_one();
    }

    analytics_fx_entry_t* found = NULL;
    for (size_t i = 0; i < cache->count; i++) {
        if (currency_equals(cache->entries[i].cur, cur)) {
            found = &cache->entries[i];
            break;
        }
    }
    if (!found) {
        if (cache->count == cache->cap) {
            size_t                ncap = cache->cap ? cache->cap * 2 : 8;
            analytics_fx_entry_t* tmp =
                (analytics_fx_entry_t*)realloc(cache->entries, ncap * sizeof(*tmp));
            if (!tmp) {
                return decimal_one();
            }
            cache->entries = tmp;
            cache->cap     = ncap;
        }
        found         = &cache->entries[cache->count++];
        found->cur    = cur;
        found->loaded = (bool*)calloc(cache->n_days, sizeof(bool));
        found->to_cny = (decimal_t*)calloc(cache->n_days, sizeof(decimal_t));
        if (!found->loaded || !found->to_cny) {
            return decimal_one();
        }
    }

    if (day_idx < cache->n_days && found->loaded[day_idx]) {
        return found->to_cny[day_idx];
    }

    decimal_t rate = decimal_one();
    if (exchange_rate_get_historical_or_latest_dec(
            (csilk_db_pool_t*)cache->pool, cur, date_str, &rate) != 0 ||
        !decimal_is_positive(rate)) {
        rate = decimal_one();
    }
    if (day_idx < cache->n_days) {
        found->loaded[day_idx] = true;
        found->to_cny[day_idx] = rate;
    }
    return rate;
}

decimal_t
analytics_fx_cache_convert_to_base(analytics_fx_cache_t* cache,
                                   decimal_t             amount,
                                   currency_t            from_cur,
                                   currency_t            base_cur,
                                   size_t                day_idx,
                                   const char*           date_str)
{
    if (decimal_is_zero(amount)) {
        return decimal_zero();
    }
    if (currency_equals(from_cur, base_cur)) {
        return amount;
    }
    decimal_t r_from = fx_cache_rate_to_cny(cache, from_cur, day_idx, date_str);
    decimal_t r_to   = fx_cache_rate_to_cny(cache, base_cur, day_idx, date_str);
    if (!decimal_is_positive(r_to)) {
        r_to = decimal_one();
    }
    decimal_t in_cny = decimal_zero();
    if (decimal_mul(amount, r_from, &in_cny) != DECIMAL_OK) {
        return amount;
    }
    decimal_t out = decimal_zero();
    if (decimal_div(in_cny, r_to, 4, ROUND_HALF_UP, &out) != DECIMAL_OK) {
        return amount;
    }
    return out;
}

analytics_asset_state_t*
analytics_find_or_add_asset(analytics_asset_state_t** arr,
                            size_t*                   count,
                            size_t*                   cap,
                            int64_t                   asset_id)
{
    for (size_t i = 0; i < *count; i++) {
        if ((*arr)[i].asset_id == asset_id) {
            return &(*arr)[i];
        }
    }
    if (*count == *cap) {
        size_t                   ncap = *cap ? (*cap * 2) : 16;
        analytics_asset_state_t* tmp =
            (analytics_asset_state_t*)realloc(*arr, ncap * sizeof(*tmp));
        if (!tmp) {
            return NULL;
        }
        *arr = tmp;
        *cap = ncap;
    }
    analytics_asset_state_t* st = &(*arr)[(*count)++];
    memset(st, 0, sizeof(*st));
    st->asset_id    = asset_id;
    st->currency    = CURRENCY_CNY;
    st->current_qty = decimal_zero();
    return st;
}

void
analytics_load_asset_price_series(csilk_db_pool_t* pool, analytics_asset_state_t* st)
{
    csilk_json_t* rows = portfolio_repo_get_asset_price_series(pool, st->asset_id);
    if (!rows || !csilk_json_is_array(rows)) {
        if (rows) {
            csilk_json_free(rows);
        }
        return;
    }
    size_t n = csilk_json_array_size(rows);
    if (n == 0) {
        csilk_json_free(rows);
        return;
    }
    st->prices = (analytics_px_rec_t*)calloc(n, sizeof(analytics_px_rec_t));
    if (!st->prices) {
        csilk_json_free(rows);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* r = csilk_json_array_get(rows, i);
        char          d[16];
        analytics_copy_ymd10(csilk_json_get_string(r, "price_date"), d);
        decimal_t px_dec = db_get_decimal(r, "price");
        double    px =
            decimal_is_positive(px_dec) ? decimal_to_double(px_dec) : db_get_num(r, "price");
        if (d[0] && px > 0.0) {
            snprintf(st->prices[st->n_prices].date, sizeof(st->prices[0].date), "%s", d);
            st->prices[st->n_prices].price = px;
            st->n_prices++;
            if (!st->has_holding) {
                const char* pcur = csilk_json_get_string(r, "currency");
                if (pcur && pcur[0]) {
                    st->currency = analytics_parse_cur_or_cny(pcur);
                }
            }
        }
    }
    csilk_json_free(rows);
}

decimal_t
analytics_apply_tx_to_asset(analytics_asset_state_t*  st,
                            const analytics_tx_rec_t* tx,
                            bool                      has_px_on_day)
{
    decimal_t   ext_cf = decimal_zero();
    const char* tp     = tx->type;

    if (strcmp(tp, "buy") == 0) {
        decimal_t nq = decimal_zero();
        if (decimal_add(st->current_qty, tx->quantity.units, &nq) == DECIMAL_OK) {
            st->current_qty = nq;
        }
        decimal_t gross = tx->amount.amount;
        if (!decimal_is_positive(gross) && decimal_is_positive(tx->quantity.units) &&
            decimal_is_positive(tx->price.unit_price)) {
            decimal_mul(tx->quantity.units, tx->price.unit_price, &gross);
        }
        decimal_add(gross, tx->fee.amount, &ext_cf);

        if (!has_px_on_day) {
            double tp_d = price_to_double(tx->price);
            if (tp_d <= 0.0 && decimal_is_positive(tx->quantity.units)) {
                tp_d = decimal_to_double(gross) / decimal_to_double(tx->quantity.units);
            }
            if (tp_d > 0.0) {
                st->last_price = tp_d;
            }
        }
    } else if (strcmp(tp, "sell") == 0) {
        decimal_t nq = decimal_zero();
        if (decimal_sub(st->current_qty, tx->quantity.units, &nq) == DECIMAL_OK) {
            st->current_qty = decimal_is_positive(nq) ? nq : decimal_zero();
        }
        decimal_t gross = tx->amount.amount;
        if (!decimal_is_positive(gross) && decimal_is_positive(tx->quantity.units) &&
            decimal_is_positive(tx->price.unit_price)) {
            decimal_mul(tx->quantity.units, tx->price.unit_price, &gross);
        }
        decimal_t net_out = decimal_zero();
        decimal_sub(gross, tx->fee.amount, &net_out);
        if (decimal_is_negative(net_out)) {
            net_out = decimal_zero();
        }
        ext_cf = decimal_neg(net_out);

        if (!has_px_on_day) {
            double tp_d = price_to_double(tx->price);
            if (tp_d > 0.0) {
                st->last_price = tp_d;
            }
        }
    } else if (strcmp(tp, "income") == 0 || strcmp(tp, "dividend") == 0 ||
               strcmp(tp, "interest") == 0) {
        if (decimal_is_positive(tx->amount.amount)) {
            ext_cf = decimal_neg(tx->amount.amount);
        }
    } else if (strcmp(tp, "stock_dividend") == 0 || strcmp(tp, "drip") == 0) {
        decimal_t nq = decimal_zero();
        if (decimal_add(st->current_qty, tx->quantity.units, &nq) == DECIMAL_OK) {
            st->current_qty = nq;
        }
        if (strcmp(tp, "drip") == 0 && !has_px_on_day) {
            double tp_d = price_to_double(tx->price);
            if (tp_d > 0.0) {
                st->last_price = tp_d;
            }
        }
    } else if (strcmp(tp, "split") == 0 && decimal_cmp(tx->quantity.units, decimal_one()) > 0) {
        decimal_t nq = decimal_zero();
        if (decimal_mul(st->current_qty, tx->quantity.units, &nq) == DECIMAL_OK) {
            st->current_qty = nq;
        }
        if (!has_px_on_day && st->last_price > 0.0) {
            double ratio = decimal_to_double(tx->quantity.units);
            if (ratio > 1.0) {
                st->last_price /= ratio;
            }
        }
    } else if (strcmp(tp, "reverse_split") == 0 &&
               decimal_cmp(tx->quantity.units, decimal_one()) > 0) {
        decimal_t nq = decimal_zero();
        if (decimal_div(st->current_qty, tx->quantity.units, 8, ROUND_HALF_UP, &nq) ==
            DECIMAL_OK) {
            st->current_qty = nq;
        }
        if (!has_px_on_day && st->last_price > 0.0) {
            double ratio = decimal_to_double(tx->quantity.units);
            if (ratio > 1.0) {
                st->last_price *= ratio;
            }
        }
    }

    return ext_cf;
}

bool
analytics_advance_asset_prices_to_date(analytics_asset_state_t* st, const char* date_str)
{
    bool matched_exact = false;
    while (st->px_cursor < st->n_prices &&
           strcmp(st->prices[st->px_cursor].date, date_str) <= 0) {
        st->last_price = st->prices[st->px_cursor].price;
        if (strcmp(st->prices[st->px_cursor].date, date_str) == 0) {
            matched_exact = true;
        }
        st->px_cursor++;
    }
    if (!matched_exact && st->has_holding && st->holding_nav_date[0] &&
        strcmp(date_str, st->holding_nav_date) >= 0 && st->holding_price > 0.0) {
        if (strcmp(date_str, st->holding_nav_date) == 0) {
            st->last_price = st->holding_price;
            matched_exact  = true;
        } else if (st->last_price <= 0.0) {
            st->last_price = st->holding_price;
        }
    }
    return matched_exact;
}
