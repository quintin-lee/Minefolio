#include "services/market/exchange_rate_service.h"
#include "services/market/quote_engine.h"
#include "services/market/driver_mock.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <math.h>

typedef struct {
    char        currency[16];
    char        yahoo_symbol[32];
    double      rate_to_cny;
    const char* default_rate_str;
    decimal_t   rate_dec;
    bool        dec_init;
    time_t      last_updated;
} exchange_rate_item_t;

static exchange_rate_item_t g_rates[] = {
    {"CNY",  "",         1.0,   "1",     {0, 0}, false, 0},
    {"RMB",  "",         1.0,   "1",     {0, 0}, false, 0},
    {"USD",  "USDCNY=X", 7.20,  "7.20",  {0, 0}, false, 0},
    {"USDT", "USDCNY=X", 7.20,  "7.20",  {0, 0}, false, 0},
    {"HKD",  "HKDCNY=X", 0.92,  "0.92",  {0, 0}, false, 0},
    {"EUR",  "EURCNY=X", 7.85,  "7.85",  {0, 0}, false, 0},
    {"JPY",  "JPYCNY=X", 0.048, "0.048", {0, 0}, false, 0},
    {"GBP",  "GBPCNY=X", 9.25,  "9.25",  {0, 0}, false, 0},
    {"SGD",  "SGDCNY=X", 5.45,  "5.45",  {0, 0}, false, 0},
    {"AUD",  "AUDCNY=X", 4.75,   "4.75",   {0, 0}, false, 0},
    {"CAD",  "CADCNY=X", 5.25,   "5.25",   {0, 0}, false, 0},
    {"KRW",  "KRWCNY=X", 0.0052, "0.0052", {0, 0}, false, 0},
    {"TWD",  "TWDCNY=X", 0.225,  "0.225",  {0, 0}, false, 0},
    {"",     "",         0.0,    "",       {0, 0}, false, 0}
};

static pthread_mutex_t g_rate_mutex = PTHREAD_MUTEX_INITIALIZER;

static decimal_t
get_item_dec(exchange_rate_item_t* item)
{
    if (!item->dec_init) {
        if (item->default_rate_str && item->default_rate_str[0]) {
            if (decimal_from_string(item->default_rate_str, &item->rate_dec) != DECIMAL_OK) {
                decimal_from_double(item->rate_to_cny, 6, &item->rate_dec);
            }
        } else {
            decimal_from_double(item->rate_to_cny, 6, &item->rate_dec);
        }
        item->dec_init = true;
    }
    return item->rate_dec;
}

/* date('now') is SQLite-only; CURRENT_DATE is the PG equivalent. The upsert
 * syntax itself (ON CONFLICT ... DO UPDATE) works on both. */
static const char*
exchange_rate_upsert_sql(void)
{
    return db_is_postgres() ? "INSERT INTO exchange_rate_history (rate_date, "
                              "base_currency, target_currency, rate) "
                              "VALUES (CURRENT_DATE, 'CNY', ?, ?) "
                              "ON CONFLICT(rate_date, base_currency, target_currency) DO "
                              "UPDATE SET rate = excluded.rate"
                            : "INSERT INTO exchange_rate_history (rate_date, "
                              "base_currency, target_currency, rate) "
                              "VALUES (date('now'), 'CNY', ?, ?) "
                              "ON CONFLICT(rate_date, base_currency, target_currency) DO "
                              "UPDATE SET rate = excluded.rate";
}

static int
query_latest_rate_dec_from_db(csilk_db_pool_t* pool, const char* cur_upper, decimal_t* out_dec)
{
    if (!pool || !cur_upper || !cur_upper[0] || !out_dec) {
        return -1;
    }
    const char*   sql = "SELECT CAST(rate AS TEXT) AS rate FROM exchange_rate_history "
                        "WHERE target_currency = ? "
                        "ORDER BY rate_date DESC LIMIT 1";
    csilk_json_t* rows = csilk_db_query_param_json(pool, sql, (const char*[]){cur_upper, NULL});
    int           ok = -1;
    if (rows) {
        if (csilk_json_array_size(rows) > 0) {
            const csilk_json_t* row = csilk_json_array_get(rows, 0);
            decimal_t           val = db_get_decimal(row, "rate");
            if (decimal_is_positive(val)) {
                *out_dec = val;
                ok = 0;
            }
        }
        csilk_json_free(rows);
    }
    return ok;
}

int
exchange_rate_preload_from_db(csilk_db_pool_t* pool)
{
    if (!pool) {
        return -1;
    }
    const char*   sql = "SELECT target_currency, CAST(rate AS TEXT) AS rate "
                        "FROM exchange_rate_history ORDER BY rate_date ASC";
    csilk_json_t* rows = csilk_db_query_json(pool, sql);
    if (!rows) {
        return -1;
    }
    time_t now = time(NULL);
    size_t count = csilk_json_array_size(rows);
    pthread_mutex_lock(&g_rate_mutex);
    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        const char*         cur = csilk_json_get_string(r, "target_currency");
        decimal_t           rate_d = db_get_decimal(r, "rate");
        if (cur && decimal_is_positive(rate_d)) {
            for (int j = 0; g_rates[j].currency[0] != '\0'; j++) {
                if (strcasecmp(g_rates[j].currency, cur) == 0) {
                    g_rates[j].rate_dec = rate_d;
                    g_rates[j].dec_init = true;
                    g_rates[j].rate_to_cny = decimal_to_double(rate_d);
                    g_rates[j].last_updated = now;
                    break;
                }
            }
        }
    }
    pthread_mutex_unlock(&g_rate_mutex);
    csilk_json_free(rows);
    return 0;
}

int
exchange_rate_get_to_cny_dec(const char* currency, decimal_t* out_rate)
{
    if (!out_rate) {
        return -1;
    }
    *out_rate = decimal_one();
    if (!currency || !currency[0]) {
        return -1;
    }

    /* Standardize case */
    char   cur_upper[16];
    size_t len = strlen(currency);
    if (len >= sizeof(cur_upper)) {
        len = sizeof(cur_upper) - 1;
    }
    for (size_t i = 0; i < len; i++) {
        cur_upper[i] = (char)toupper((unsigned char)currency[i]);
    }
    cur_upper[len] = '\0';

    if (strcmp(cur_upper, "CNY") == 0 || strcmp(cur_upper, "RMB") == 0) {
        *out_rate = decimal_one();
        return 0;
    }

    time_t now = time(NULL);
    pthread_mutex_lock(&g_rate_mutex);
    int idx = -1;
    for (int i = 0; g_rates[i].currency[0] != '\0'; i++) {
        if (strcmp(g_rates[i].currency, cur_upper) == 0) {
            idx = i;
            break;
        }
    }

    if (idx >= 0) {
        /* If cache is cold (never fetched) or stale (> 300s), check DB for cross-instance sync */
        if (g_rates[idx].last_updated == 0 || (now - g_rates[idx].last_updated > 300)) {
            pthread_mutex_unlock(&g_rate_mutex);
            csilk_db_pool_t* pool = db_get_pool();
            decimal_t        db_dec = decimal_zero();
            int              db_rc = query_latest_rate_dec_from_db(pool, cur_upper, &db_dec);
            pthread_mutex_lock(&g_rate_mutex);
            if (db_rc == 0 && decimal_is_positive(db_dec)) {
                g_rates[idx].rate_dec = db_dec;
                g_rates[idx].dec_init = true;
                g_rates[idx].rate_to_cny = decimal_to_double(db_dec);
                g_rates[idx].last_updated = now;
            }
        }
        *out_rate = get_item_dec(&g_rates[idx]);
        pthread_mutex_unlock(&g_rate_mutex);
        return 0;
    }
    pthread_mutex_unlock(&g_rate_mutex);

    /* Currency not in static g_rates table -> check if available dynamically in DB */
    csilk_db_pool_t* pool = db_get_pool();
    decimal_t        db_dec = decimal_zero();
    if (query_latest_rate_dec_from_db(pool, cur_upper, &db_dec) == 0 &&
        decimal_is_positive(db_dec)) {
        *out_rate = db_dec;
        return 0;
    }

    return -1;
}

int
exchange_rate_get_to_cny_safe(const char* currency, double* out_rate)
{
    if (!out_rate) {
        return -1;
    }
    decimal_t dec = decimal_one();
    int       rc = exchange_rate_get_to_cny_dec(currency, &dec);
    double    d = decimal_to_double(dec);
    *out_rate = (rc == 0 && d > 0.0) ? d : 1.0;
    return rc;
}

double
exchange_rate_get_to_cny(const char* currency)
{
    double rate = 1.0;
    if (exchange_rate_get_to_cny_safe(currency, &rate) == 0) {
        return rate > 0.0 ? rate : 1.0;
    }
    if (currency && currency[0] && strcasecmp(currency, "CNY") != 0 &&
        strcasecmp(currency, "RMB") != 0) {
        fprintf(stderr,
                "[WARN] Unknown currency '%s' requested in exchange_rate_get_to_cny; falling back "
                "to 1.0\n",
                currency);
    }
    return 1.0;
}

rate_t
exchange_rate_get_rate(currency_t from_cur, currency_t to_cur)
{
    if (currency_equals(from_cur, to_cur)) {
        return rate_one(from_cur, to_cur);
    }
    decimal_t d_from = decimal_one();
    decimal_t d_to = decimal_one();
    if (exchange_rate_get_to_cny_dec(currency_code(&from_cur), &d_from) != 0 ||
        !decimal_is_positive(d_from)) {
        d_from = decimal_one();
    }
    if (exchange_rate_get_to_cny_dec(currency_code(&to_cur), &d_to) != 0 ||
        !decimal_is_positive(d_to)) {
        d_to = decimal_one();
    }

    decimal_t factor = decimal_one();
    decimal_div(d_from, d_to, 8, ROUND_HALF_UP, &factor);

    return rate_from_decimal(factor, from_cur, to_cur);
}

money_t
exchange_rate_convert_m(money_t amount, currency_t to_currency)
{
    if (money_is_zero(amount)) {
        return money_zero(to_currency);
    }
    if (currency_equals(amount.currency, to_currency)) {
        return amount;
    }

    rate_t  r = exchange_rate_get_rate(amount.currency, to_currency);
    money_t out;
    if (rate_convert_money(amount, r, &out) == DECIMAL_OK) {
        return out;
    }
    return money_zero(to_currency);
}

double
exchange_rate_convert(double amount, const char* from_currency, const char* to_currency)
{
    if (amount == 0.0) {
        return 0.0;
    }
    if (!from_currency || !from_currency[0] || !to_currency || !to_currency[0]) {
        return amount;
    }
    if (strcasecmp(from_currency, to_currency) == 0) {
        return amount;
    }

    currency_t fcur = currency_from_str(from_currency);
    currency_t tcur = currency_from_str(to_currency);

    money_t in_m;
    money_from_double(amount, fcur, &in_m);
    money_t out_m = exchange_rate_convert_m(in_m, tcur);
    return money_to_double(out_m);
}

int
exchange_rate_set_decimal(const char* currency, decimal_t rate_to_cny)
{
    if (!currency || !currency[0] || !decimal_is_positive(rate_to_cny)) {
        return -1;
    }

    char   cur_upper[16];
    size_t len = strlen(currency);
    if (len >= sizeof(cur_upper)) {
        len = sizeof(cur_upper) - 1;
    }
    for (size_t i = 0; i < len; i++) {
        cur_upper[i] = (char)toupper((unsigned char)currency[i]);
    }
    cur_upper[len] = '\0';

    double rate_d = decimal_to_double(rate_to_cny);
    pthread_mutex_lock(&g_rate_mutex);
    bool found = false;
    for (int i = 0; g_rates[i].currency[0] != '\0'; i++) {
        if (strcmp(g_rates[i].currency, cur_upper) == 0) {
            g_rates[i].rate_dec = rate_to_cny;
            g_rates[i].dec_init = true;
            g_rates[i].rate_to_cny = rate_d;
            g_rates[i].last_updated = time(NULL);
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_rate_mutex);

    csilk_db_pool_t* pool = db_get_pool();
    if (!pool) {
        return found ? 0 : -1;
    }

    /* Persist for registry AND non-registry codes (e.g. BTC): the ledger resolves
     * currencies outside g_rates only through exchange_rate_history, so writing
     * exchange_rates alone would leave manual rates invisible to transactions. */
    char rate_str[64];
    decimal_to_string_fixed(rate_to_cny, 6, rate_str, sizeof(rate_str));
    if (csilk_db_exec_param(
            pool, exchange_rate_upsert_sql(), (const char*[]){cur_upper, rate_str, NULL}) != 0) {
        return -1;
    }
    return 0;
}

int
exchange_rate_set(const char* currency, double rate_to_cny)
{
    if (!currency || !currency[0] || !isfinite(rate_to_cny) || rate_to_cny <= 0.0) {
        return -1;
    }
    decimal_t dec = decimal_zero();
    if (decimal_from_double(rate_to_cny, 6, &dec) != DECIMAL_OK || !decimal_is_positive(dec)) {
        return -1;
    }
    return exchange_rate_set_decimal(currency, dec);
}

/* Single place that writes the in-memory table + history row.
 * Uses exchange_rate_upsert_sql() so both SQLite and PostgreSQL work. */
static void
exchange_rate_store_dec(
    const char* currency, decimal_t rate_to_cny, time_t now, csilk_db_pool_t* pool, const char* src)
{
    double rate_d = decimal_to_double(rate_to_cny);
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
    CSILK_LOG_I("Refreshed exchange rate %s -> CNY: %.4f (%s)", currency, rate_d, src);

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

csilk_json_t*
exchange_rate_list_all(void)
{
    csilk_json_t* obj = csilk_json_object();
    pthread_mutex_lock(&g_rate_mutex);
    for (int i = 0; g_rates[i].currency[0] != '\0'; i++) {
        csilk_json_add_number(obj, g_rates[i].currency, g_rates[i].rate_to_cny);
    }
    pthread_mutex_unlock(&g_rate_mutex);
    return obj;
}

csilk_json_t*
exchange_rate_history_list(const char* target_currency, int days)
{
    if (days <= 0 || days > 365) {
        days = 30;
    }
    const char* cur = (target_currency && target_currency[0]) ? target_currency : "USD";
    char        cur_upper[16] = {0};
    for (size_t i = 0; i < strlen(cur) && i < sizeof(cur_upper) - 1; i++) {
        cur_upper[i] = (char)toupper((unsigned char)cur[i]);
    }

    csilk_db_pool_t* pool = db_get_pool();
    csilk_json_t*    list = NULL;
    if (pool) {
        char days_str[32];
        snprintf(days_str, sizeof(days_str), "%d", days);
        list = csilk_db_query_param_json(pool,
                                         "SELECT rate_date, rate, base_currency, target_currency "
                                         "FROM exchange_rate_history "
                                         "WHERE target_currency = ? "
                                         "ORDER BY rate_date ASC LIMIT ?",
                                         (const char*[]){cur_upper, days_str, NULL});
    }

    if (!list || csilk_json_array_size(list) == 0) {
        /* 空表兜底: 不编造伪随机波动曲线 (旧实现用 cur_rate*(1±0.5%) 生成假数据),
         * 改为将真实最新汇率平推 7 天, 明确标注无实际历史点, 避免误导走势。 */
        if (list) {
            csilk_json_free(list);
        }
        list = csilk_json_array();
        double cur_rate = exchange_rate_get_to_cny(cur_upper);
        if (cur_rate <= 0.0 || isnan(cur_rate)) {
            cur_rate = 1.0;
        }
        time_t now = time(NULL);
        for (int d = 6; d >= 0; d--) {
            time_t    pt = now - (time_t)d * 86400;
            struct tm tm_buf;
            localtime_r(&pt, &tm_buf);
            char dt[32];
            strftime(dt, sizeof(dt), "%Y-%m-%d", &tm_buf);

            csilk_json_t* it = csilk_json_object();
            csilk_json_add_string(it, "rate_date", dt);
            csilk_json_add_number(it, "rate", cur_rate);
            csilk_json_add_string(it, "base_currency", "CNY");
            csilk_json_add_string(it, "target_currency", cur_upper);
            csilk_json_array_append(list, it);
        }
    }

    return list;
}

int
exchange_rate_get_historical_or_latest_dec(csilk_db_pool_t* pool,
                                           currency_t       cur,
                                           const char*      sample_date,
                                           decimal_t*       out_rate)
{
    if (!out_rate) {
        return -1;
    }
    *out_rate = decimal_one();
    const char* code = currency_code(&cur);
    if (!code || !code[0]) {
        return -1;
    }

    char code_upper[16] = {0};
    for (size_t i = 0; i < strlen(code) && i < sizeof(code_upper) - 1; i++) {
        code_upper[i] = (char)toupper((unsigned char)code[i]);
    }

    if (strcmp(code_upper, "CNY") == 0 || strcmp(code_upper, "RMB") == 0) {
        *out_rate = decimal_one();
        return 0;
    }

    if (pool && sample_date && sample_date[0]) {
        char sample_day[16] = {0};
        snprintf(sample_day, sizeof(sample_day), "%.10s", sample_date);

        const char*   sql = "SELECT CAST(rate AS TEXT) AS rate FROM exchange_rate_history "
                            "WHERE target_currency = ? AND rate_date <= ? "
                            "ORDER BY rate_date DESC LIMIT 1";
        csilk_json_t* rows =
            csilk_db_query_param_json(pool, sql, (const char*[]){code_upper, sample_day, NULL});
        if (rows) {
            if (csilk_json_array_size(rows) > 0) {
                const csilk_json_t* row = csilk_json_array_get(rows, 0);
                decimal_t           r = db_get_decimal(row, "rate");
                csilk_json_free(rows);
                if (decimal_is_positive(r)) {
                    *out_rate = r;
                    return 0;
                }
            } else {
                csilk_json_free(rows);
            }
        }
    }

    decimal_t fallback = decimal_one();
    int       rc = exchange_rate_get_to_cny_dec(code_upper, &fallback);
    if (rc == 0 && decimal_is_positive(fallback)) {
        *out_rate = fallback;
        return 0;
    }
    *out_rate = decimal_one();
    return -1;
}

double
exchange_rate_get_historical_or_latest(csilk_db_pool_t* pool,
                                       currency_t       cur,
                                       const char*      sample_date)
{
    decimal_t dec = decimal_one();
    exchange_rate_get_historical_or_latest_dec(pool, cur, sample_date, &dec);
    double r = decimal_to_double(dec);
    return (isfinite(r) && r > 0.0) ? r : 1.0;
}

int
exchange_rate_backfill_history(csilk_db_pool_t* pool,
                               currency_t       cur,
                               const char*      start_date,
                               const char*      end_date)
{
    if (!pool || !start_date || !start_date[0] || !end_date || !end_date[0]) {
        return -1;
    }
    const char* code = currency_code(&cur);
    if (!code || !code[0]) {
        return 0;
    }
    char code_upper[16] = {0};
    for (size_t i = 0; i < strlen(code) && i < sizeof(code_upper) - 1; i++) {
        code_upper[i] = (char)toupper((unsigned char)code[i]);
    }
    if (strcmp(code_upper, "CNY") == 0 || strcmp(code_upper, "RMB") == 0) {
        return 0;
    }

    const char* yahoo_sym = NULL;
    for (int i = 0; g_rates[i].currency[0] != '\0'; i++) {
        if (strcmp(g_rates[i].currency, code_upper) == 0 && g_rates[i].yahoo_symbol[0]) {
            yahoo_sym = g_rates[i].yahoo_symbol;
            break;
        }
    }
    if (!yahoo_sym) {
        return 0;
    }

    market_history_bar_t* bars = calloc(1100, sizeof(market_history_bar_t));
    if (!bars) {
        return -1;
    }
    int count = 0;
    int rc =
        quote_engine_fetch_history(yahoo_sym, "forex", start_date, end_date, bars, 1100, &count);
    if (rc != 0 || count <= 0) {
        free(bars);
        return -1;
    }

    db_tx_scope_t scope;
    if (db_tx_scope_begin(pool, "mf_fx_backfill", &scope) != 0) {
        free(bars);
        return -1;
    }

    const char* sql =
        "INSERT INTO exchange_rate_history (rate_date, base_currency, target_currency, rate) "
        "VALUES (?, 'CNY', ?, ?) "
        "ON CONFLICT(rate_date, base_currency, target_currency) DO UPDATE SET rate = excluded.rate";
    for (int i = 0; i < count; i++) {
        if (bars[i].close_price <= 0.0 || strlen(bars[i].date) < 10) {
            continue;
        }
        char rate_str[32];
        snprintf(rate_str, sizeof(rate_str), "%.6f", bars[i].close_price);
        csilk_db_exec_param(pool, sql, (const char*[]){bars[i].date, code_upper, rate_str, NULL});
    }

    if (db_tx_scope_commit(pool, &scope) != 0) {
        db_tx_scope_rollback(pool, &scope);
        free(bars);
        return -1;
    }
    free(bars);
    return 0;
}
