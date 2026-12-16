#include "services/market/exchange_rate_service.h"
#include "services/market/exchange_rate_internal.h"
#include "services/market/quote_engine.h"
#include "services/market/driver_mock.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Single place that writes the in-memory table + history row.
 * Uses exchange_rate_upsert_sql() so both SQLite and PostgreSQL work. */
static void
exchange_rate_store_dec(
    const char* currency, decimal_t rate_to_cny, time_t now, csilk_db_pool_t* pool, const char* src)
{
    double rate_d = decimal_to_double(rate_to_cny);
    bool   pinned = exchange_rate_has_manual_override(pool, currency);
    if (!pinned) {
        pthread_mutex_lock(&g_rate_mutex);
        for (int i = 0; g_rates[i].currency[0] != '\0'; i++) {
            if (strcmp(g_rates[i].currency, currency) == 0) {
                g_rates[i].rate_dec = rate_to_cny;
                g_rates[i].dec_init = true;
                g_rates[i].rate_to_cny = rate_d;
                g_rates[i].last_updated = now;
                break;
            }
        }
        pthread_mutex_unlock(&g_rate_mutex);
    }
    CSILK_LOG_I("Refreshed exchange rate %s -> CNY: %.4f (%s%s)",
                currency,
                rate_d,
                src,
                pinned ? ", manual pin preserved" : "");

    if (pool) {
        char rate_str[64];
        decimal_to_string_fixed(rate_to_cny, 6, rate_str, sizeof(rate_str));
        csilk_db_exec_param(
            pool, exchange_rate_upsert_sql(), (const char*[]){currency, rate_str, NULL});
    }
}

static void
exchange_rate_store(
    const char* currency, double rate_to_cny, time_t now, csilk_db_pool_t* pool, const char* src)
{
    decimal_t dec = decimal_zero();
    if (decimal_from_double(rate_to_cny, 6, &dec) == DECIMAL_OK && decimal_is_positive(dec)) {
        exchange_rate_store_dec(currency, dec, now, pool, src);
    }
}

/* Frankfurter fallback: ECB euro reference rates (EUR base, updated daily).
 * XXX->CNY is derived as EURCNY/EURXXX. Only used for currencies whose
 * fast batch or Yahoo fetch failed. */
static void
exchange_rate_fallback_frankfurter(char             failed[][16],
                                   int              n_failed,
                                   time_t           now,
                                   csilk_db_pool_t* pool)
{
    size_t len = 0;
    char*  body = quote_engine_http_get(
        "https://api.frankfurter.dev/v1/latest?from=EUR&to=USD,CNY,HKD,JPY,GBP,SGD,AUD,CAD,KRW",
        NULL,
        4,
        &len);
    if (!body || len == 0) {
        for (int i = 0; i < n_failed; i++) {
            CSILK_LOG_I("Exchange rate %s: frankfurter unavailable, deferring to yahoo", failed[i]);
        }
        return;
    }

    csilk_json_t* root = csilk_json_parse(body);
    free(body);
    csilk_json_t* rates = root ? csilk_json_get(root, "rates") : NULL;
    decimal_t     cny_per_eur_d = rates ? db_get_decimal(rates, "CNY") : decimal_zero();
    if (!rates || !decimal_is_positive(cny_per_eur_d)) {
        for (int i = 0; i < n_failed; i++) {
            CSILK_LOG_I("Exchange rate %s: frankfurter response invalid, deferring to yahoo",
                        failed[i]);
        }
        if (root) {
            csilk_json_free(root);
        }
        return;
    }

    for (int i = 0; i < n_failed; i++) {
        /* USDT is pegged to USD; frankfurter codes match ours otherwise. */
        const char* eur_sym = (strcmp(failed[i], "USDT") == 0) ? "USD" : failed[i];
        decimal_t   x_per_eur_d = db_get_decimal(rates, eur_sym);
        decimal_t   cross_d = decimal_zero();
        if (decimal_is_positive(x_per_eur_d) &&
            decimal_div(cny_per_eur_d, x_per_eur_d, 6, ROUND_HALF_UP, &cross_d) == DECIMAL_OK &&
            decimal_is_positive(cross_d)) {
            exchange_rate_store_dec(failed[i], cross_d, now, pool, "frankfurter");
        } else {
            CSILK_LOG_I("Exchange rate %s: no frankfurter cross rate, deferring to yahoo",
                        failed[i]);
        }
    }
    csilk_json_free(root);
}

static void
exchange_rate_refresh_fast_batch(time_t           now,
                                 csilk_db_pool_t* pool,
                                 char             failed[][16],
                                 int*             out_n_failed)
{
    size_t len = 0;
    /* Tencent 无 KRW 对；KRW 每轮由 Frankfurter 兜底刷新。 */
    char*  body = quote_engine_http_get(
        "https://qt.gtimg.cn/"
        "q=whUSDCNY,whEURCNY,whHKDCNY,whGBPCNY,whSGDCNY,whAUDCNY,whCADCNY,whCNYJPY,whTWDCNY",
        NULL,
        4,
        &len);
    if (!body || len == 0) {
        if (body) {
            free(body);
        }
        int n = 0;
        for (int i = 0; g_rates[i].currency[0] != '\0'; i++) {
            if (g_rates[i].yahoo_symbol[0] && n < 16) {
                snprintf(failed[n++], sizeof(failed[0]), "%.15s", g_rates[i].currency);
            }
        }
        *out_n_failed = n;
        return;
    }

    char* saveptr = NULL;
    char* line = strtok_r(body, "\n\r", &saveptr);
    while (line) {
        if (strncmp(line, "v_wh", 4) == 0) {
            char* q1 = strchr(line, '"');
            char* q2 = q1 ? strrchr(q1 + 1, '"') : NULL;
            if (q1 && q2 && q2 > q1) {
                *q2 = '\0';
                char* content = q1 + 1;
                char* parts[8] = {0};
                int   part_cnt = 0;
                char* tok_save = NULL;
                char* tok = strtok_r(content, "~", &tok_save);
                while (tok && part_cnt < 8) {
                    parts[part_cnt++] = tok;
                    tok = strtok_r(NULL, "~", &tok_save);
                }
                if (part_cnt >= 4) {
                    double rate = atof(parts[3]);
                    if (rate > 0.0) {
                        if (strstr(line, "whUSDCNY")) {
                            exchange_rate_store("USD", rate, now, pool, "tencent");
                            exchange_rate_store("USDT", rate, now, pool, "tencent");
                        } else if (strstr(line, "whEURCNY")) {
                            exchange_rate_store("EUR", rate, now, pool, "tencent");
                        } else if (strstr(line, "whHKDCNY")) {
                            exchange_rate_store("HKD", rate, now, pool, "tencent");
                        } else if (strstr(line, "whGBPCNY")) {
                            exchange_rate_store("GBP", rate, now, pool, "tencent");
                        } else if (strstr(line, "whSGDCNY")) {
                            exchange_rate_store("SGD", rate, now, pool, "tencent");
                        } else if (strstr(line, "whAUDCNY")) {
                            exchange_rate_store("AUD", rate, now, pool, "tencent");
                        } else if (strstr(line, "whCADCNY")) {
                            exchange_rate_store("CAD", rate, now, pool, "tencent");
                        } else if (strstr(line, "whTWDCNY")) {
                            exchange_rate_store("TWD", rate, now, pool, "tencent");
                        } else if (strstr(line, "whCNYJPY")) {
                            exchange_rate_store("JPY", 1.0 / rate, now, pool, "tencent");
                        }
                    }
                }
            }
        }
        line = strtok_r(NULL, "\n\r", &saveptr);
    }
    free(body);

    int n = 0;
    pthread_mutex_lock(&g_rate_mutex);
    for (int i = 0; g_rates[i].currency[0] != '\0'; i++) {
        if (!g_rates[i].yahoo_symbol[0]) {
            continue;
        }
        if (g_rates[i].last_updated < now - 5) {
            if (n < 16) {
                snprintf(failed[n++], sizeof(failed[0]), "%.15s", g_rates[i].currency);
            }
        }
    }
    pthread_mutex_unlock(&g_rate_mutex);
    *out_n_failed = n;
}

void
exchange_rate_refresh_all(void)
{
    /* Offline mock mode returns placeholder prices (e.g. 100.0) for FX
     * symbols; never let it overwrite the rate table. */
    if (market_mock_enabled()) {
        return;
    }

    time_t           now = time(NULL);
    csilk_db_pool_t* pool = db_get_pool();
    char             failed[16][16];
    int              n_failed = 0;

    /* 1. Fast batch fetch (<100ms) for all major FX pairs */
    exchange_rate_refresh_fast_batch(now, pool, failed, &n_failed);

    /* 2. Fallback to Frankfurter ECB reference rates for any missing currency */
    if (n_failed > 0) {
        char still_failed[16][16];
        int  n_still_failed = 0;
        exchange_rate_fallback_frankfurter(failed, n_failed, now, pool);

        pthread_mutex_lock(&g_rate_mutex);
        for (int i = 0; i < n_failed; i++) {
            for (int j = 0; g_rates[j].currency[0] != '\0'; j++) {
                if (strcmp(g_rates[j].currency, failed[i]) == 0) {
                    if (g_rates[j].last_updated < now - 5 && n_still_failed < 16) {
                        snprintf(still_failed[n_still_failed++],
                                 sizeof(still_failed[0]),
                                 "%.15s",
                                 failed[i]);
                    }
                    break;
                }
            }
        }
        pthread_mutex_unlock(&g_rate_mutex);

        /* 3. Fallback to Yahoo Finance for any remaining currencies */
        for (int i = 0; i < n_still_failed; i++) {
            for (int j = 0; g_rates[j].currency[0] != '\0'; j++) {
                if (strcmp(g_rates[j].currency, still_failed[i]) == 0 &&
                    g_rates[j].yahoo_symbol[0]) {
                    market_quote_t q;
                    if (quote_engine_fetch_quote(g_rates[j].yahoo_symbol, "yahoo", &q) == 0 &&
                        q.current_price > 0) {
                        exchange_rate_store(
                            g_rates[j].currency, q.current_price, now, pool, "yahoo");
                    }
                    break;
                }
            }
        }

        /* Only report a stale-rate warning once every source has been exhausted. */
        char stale[16][16];
        int  n_stale = 0;
        pthread_mutex_lock(&g_rate_mutex);
        for (int i = 0; i < n_still_failed; i++) {
            for (int j = 0; g_rates[j].currency[0] != '\0'; j++) {
                if (strcmp(g_rates[j].currency, still_failed[i]) == 0) {
                    if (g_rates[j].last_updated < now - 5 && n_stale < 16) {
                        snprintf(stale[n_stale++], sizeof(stale[0]), "%.15s", still_failed[i]);
                    }
                    break;
                }
            }
        }
        pthread_mutex_unlock(&g_rate_mutex);
        for (int i = 0; i < n_stale; i++) {
            CSILK_LOG_W("Exchange rate %s: all fx sources failed, keeping stale value", stale[i]);
        }
    }
}
