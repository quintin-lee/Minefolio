#pragma once
#include "core/financial/decimal.h"
#include "csilk/csilk.h"
#include <pthread.h>
#include <stdbool.h>
#include <time.h>

/* Internal FX registry shared by exchange_rate_service.c (lookup/write paths)
 * and exchange_rate_refresh.c (remote refresh/fallback). Not a public API. */

typedef struct {
    char        currency[16];
    char        yahoo_symbol[32];
    double      rate_to_cny;
    const char* default_rate_str;
    decimal_t   rate_dec;
    bool        dec_init;
    time_t      last_updated;
} exchange_rate_item_t;

extern exchange_rate_item_t g_rates[];
extern pthread_mutex_t      g_rate_mutex;

/* INSERT ... ON CONFLICT upsert for exchange_rate_history (dialect aware). */
const char* exchange_rate_upsert_sql(void);

/* True when exchange_rates has an active manual=1 pin for currency <-> CNY. */
bool exchange_rate_has_manual_override(csilk_db_pool_t* pool, const char* currency);
