#include "services/market/quote_driver.h"
#include <ctype.h>
#include <pthread.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>

static pthread_mutex_t g_registry_mutex = PTHREAD_MUTEX_INITIALIZER;
static quote_driver_t* g_drivers[QUOTE_DRIVER_MAX_REGISTERED];
static int             g_driver_count = 0;
static bool            g_registry_initialized = false;

static void
sort_drivers_stable(quote_driver_t** arr, int count, bool by_history_priority)
{
    for (int i = 1; i < count; i++) {
        quote_driver_t* key = arr[i];
        int key_prio = by_history_priority ? key->history_priority : key->default_priority;
        int j = i - 1;
        while (j >= 0) {
            int cur_prio =
                by_history_priority ? arr[j]->history_priority : arr[j]->default_priority;
            if (cur_prio <= key_prio) {
                break;
            }
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
}

static int
register_locked(quote_driver_t* driver)
{
    if (!driver || !driver->name || !driver->name[0]) {
        return -1;
    }
    for (int i = 0; i < g_driver_count; i++) {
        if (g_drivers[i] && strcasecmp(g_drivers[i]->name, driver->name) == 0) {
            g_drivers[i] = driver;
            sort_drivers_stable(g_drivers, g_driver_count, false);
            return 0;
        }
    }
    if (g_driver_count >= QUOTE_DRIVER_MAX_REGISTERED) {
        return -1;
    }
    g_drivers[g_driver_count++] = driver;
    sort_drivers_stable(g_drivers, g_driver_count, false);
    return 0;
}

static void
register_builtins_locked(void)
{
    g_driver_count = 0;
    memset(g_drivers, 0, sizeof(g_drivers));
    (void)register_locked(get_eastmoney_driver());
    (void)register_locked(get_tencent_driver());
    (void)register_locked(get_crypto_driver());
    (void)register_locked(get_coingecko_driver());
    (void)register_locked(get_yahoo_driver());
    g_registry_initialized = true;
}

static void
ensure_initialized_locked(void)
{
    if (!g_registry_initialized) {
        register_builtins_locked();
    }
}

void
quote_driver_registry_init(void)
{
    pthread_mutex_lock(&g_registry_mutex);
    ensure_initialized_locked();
    pthread_mutex_unlock(&g_registry_mutex);
}

int
quote_driver_register(quote_driver_t* driver)
{
    if (!driver || !driver->name || !driver->name[0]) {
        return -1;
    }
    pthread_mutex_lock(&g_registry_mutex);
    ensure_initialized_locked();
    int rc = register_locked(driver);
    pthread_mutex_unlock(&g_registry_mutex);
    return rc;
}

int
quote_driver_unregister(const char* name)
{
    if (!name || !name[0]) {
        return -1;
    }
    pthread_mutex_lock(&g_registry_mutex);
    ensure_initialized_locked();
    int found = -1;
    for (int i = 0; i < g_driver_count; i++) {
        if (g_drivers[i] && strcasecmp(g_drivers[i]->name, name) == 0) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        pthread_mutex_unlock(&g_registry_mutex);
        return -1;
    }
    for (int i = found; i < g_driver_count - 1; i++) {
        g_drivers[i] = g_drivers[i + 1];
    }
    g_driver_count--;
    g_drivers[g_driver_count] = NULL;
    pthread_mutex_unlock(&g_registry_mutex);
    return 0;
}

void
quote_driver_registry_reset(void)
{
    pthread_mutex_lock(&g_registry_mutex);
    register_builtins_locked();
    pthread_mutex_unlock(&g_registry_mutex);
}

int
quote_driver_list(quote_driver_t** out_drivers, int max_drivers)
{
    if (!out_drivers || max_drivers <= 0) {
        return 0;
    }
    pthread_mutex_lock(&g_registry_mutex);
    ensure_initialized_locked();
    int n = g_driver_count < max_drivers ? g_driver_count : max_drivers;
    for (int i = 0; i < n; i++) {
        out_drivers[i] = g_drivers[i];
    }
    pthread_mutex_unlock(&g_registry_mutex);
    return n;
}

bool
quote_driver_matches_source(const quote_driver_t* drv, const char* source_type)
{
    if (!drv || !source_type || !source_type[0]) {
        return false;
    }
    if (drv->source_type && strcasecmp(drv->source_type, source_type) == 0) {
        return true;
    }
    if (drv->name && strcasecmp(drv->name, source_type) == 0) {
        return true;
    }
    if (drv->source_aliases) {
        for (int i = 0; drv->source_aliases[i] != NULL; i++) {
            if (strcasecmp(drv->source_aliases[i], source_type) == 0) {
                return true;
            }
        }
    }
    return false;
}

quote_driver_t*
quote_driver_find(const char* name_or_source)
{
    if (!name_or_source || !name_or_source[0]) {
        return NULL;
    }
    quote_driver_t* drivers[QUOTE_DRIVER_MAX_REGISTERED];
    int             count = quote_driver_list(drivers, QUOTE_DRIVER_MAX_REGISTERED);

    for (int i = 0; i < count; i++) {
        if (drivers[i] && drivers[i]->name && strcasecmp(drivers[i]->name, name_or_source) == 0) {
            return drivers[i];
        }
    }
    for (int i = 0; i < count; i++) {
        if (quote_driver_matches_source(drivers[i], name_or_source)) {
            return drivers[i];
        }
    }
    return NULL;
}

static bool
symbol_looks_sge_gold(const char* sym)
{
    if (!sym || !sym[0]) {
        return false;
    }
    return strcasestr(sym, "AU99") != NULL || strcasestr(sym, "AUTD") != NULL ||
           strcasestr(sym, "Au(T+D)") != NULL;
}

static bool
symbol_looks_pure_6digits(const char* sym)
{
    if (!sym || strlen(sym) != 6) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        if (!isdigit((unsigned char)sym[i])) {
            return false;
        }
    }
    return true;
}

static bool
symbol_looks_cn_hk_equity(const char* sym)
{
    if (!sym || !sym[0]) {
        return false;
    }
    return strncasecmp(sym, "sh", 2) == 0 || strncasecmp(sym, "sz", 2) == 0 ||
           strncasecmp(sym, "bj", 2) == 0 || strncasecmp(sym, "hk", 2) == 0 ||
           strcasestr(sym, ".HK") != NULL || strcasestr(sym, ".SH") != NULL ||
           strcasestr(sym, ".SZ") != NULL;
}

static void
append_unique_driver(quote_driver_t** out_order, int* io_count, int max_order, quote_driver_t* drv)
{
    if (!drv || *io_count >= max_order) {
        return;
    }
    for (int i = 0; i < *io_count; i++) {
        if (out_order[i] == drv) {
            return;
        }
    }
    out_order[(*io_count)++] = drv;
}

static void
append_matching_drivers(quote_driver_t** candidates,
                        int              cand_count,
                        const char*      source_type,
                        quote_driver_t** out_order,
                        int*             io_count,
                        int              max_order)
{
    for (int i = 0; i < cand_count; i++) {
        if (quote_driver_matches_source(candidates[i], source_type)) {
            append_unique_driver(out_order, io_count, max_order, candidates[i]);
        }
    }
}

int
quote_driver_route_quote(const char*      symbol,
                         const char*      source_type,
                         quote_driver_t** out_order,
                         int              max_order)
{
    if (!symbol || !symbol[0] || !out_order || max_order <= 0) {
        return 0;
    }

    quote_driver_t* registered[QUOTE_DRIVER_MAX_REGISTERED];
    int             n_reg = quote_driver_list(registered, QUOTE_DRIVER_MAX_REGISTERED);

    quote_driver_t* capable[QUOTE_DRIVER_MAX_REGISTERED];
    int             n_cap = 0;
    for (int i = 0; i < n_reg; i++) {
        if (registered[i] && registered[i]->fetch_single) {
            capable[n_cap++] = registered[i];
        }
    }

    int  n_order = 0;
    bool has_source = (source_type && source_type[0]);

    /* 黄金只路由到支持 gold_cn 的驱动，不向无 SGE 行情的驱动兜底 */
    if (symbol_looks_sge_gold(symbol)) {
        append_matching_drivers(capable, n_cap, "gold_cn", out_order, &n_order, max_order);
        return n_order;
    }

    if (symbol_looks_pure_6digits(symbol)) {
        if (has_source) {
            append_matching_drivers(capable, n_cap, source_type, out_order, &n_order, max_order);
        }
        append_matching_drivers(capable, n_cap, "fund_cn", out_order, &n_order, max_order);
        append_matching_drivers(capable, n_cap, "stock_cn", out_order, &n_order, max_order);
    } else if (has_source) {
        append_matching_drivers(capable, n_cap, source_type, out_order, &n_order, max_order);
    }

    if (n_order == 0) {
        for (int i = 0; i < n_cap; i++) {
            append_unique_driver(out_order, &n_order, max_order, capable[i]);
        }
        return n_order;
    }

    for (int i = 0; i < n_cap; i++) {
        if (capable[i]->allow_fallback) {
            append_unique_driver(out_order, &n_order, max_order, capable[i]);
        }
    }
    return n_order;
}

int
quote_driver_route_history(const char*      symbol,
                           const char*      source_type,
                           quote_driver_t** out_order,
                           int              max_order)
{
    if (!symbol || !symbol[0] || !out_order || max_order <= 0) {
        return 0;
    }

    quote_driver_t* registered[QUOTE_DRIVER_MAX_REGISTERED];
    int             n_reg = quote_driver_list(registered, QUOTE_DRIVER_MAX_REGISTERED);

    quote_driver_t* capable[QUOTE_DRIVER_MAX_REGISTERED];
    quote_driver_t* by_history[QUOTE_DRIVER_MAX_REGISTERED];
    int             n_cap = 0;
    for (int i = 0; i < n_reg; i++) {
        if (registered[i] && registered[i]->fetch_history) {
            capable[n_cap] = registered[i];
            by_history[n_cap] = registered[i];
            n_cap++;
        }
    }
    sort_drivers_stable(by_history, n_cap, true);

    int  n_order = 0;
    bool has_source = (source_type && source_type[0]);

    if (symbol_looks_sge_gold(symbol)) {
        append_matching_drivers(capable, n_cap, "gold_cn", out_order, &n_order, max_order);
    } else if (has_source) {
        append_matching_drivers(capable, n_cap, source_type, out_order, &n_order, max_order);
    } else if (symbol_looks_pure_6digits(symbol)) {
        append_matching_drivers(capable, n_cap, "fund_cn", out_order, &n_order, max_order);
        append_matching_drivers(capable, n_cap, "stock_cn", out_order, &n_order, max_order);
    } else if (symbol_looks_cn_hk_equity(symbol)) {
        append_matching_drivers(capable, n_cap, "stock_cn", out_order, &n_order, max_order);
    }

    for (int i = 0; i < n_cap; i++) {
        if (by_history[i]->allow_fallback || n_order == 0) {
            append_unique_driver(out_order, &n_order, max_order, by_history[i]);
        }
    }
    return n_order;
}
