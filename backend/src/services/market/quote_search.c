#include "services/market/quote_engine.h"
#include "services/market/quote_driver.h"
#include "services/market/driver_mock.h"

#include <ctype.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define MF_SEARCH_MAX_ITEMS 30
#define MF_SEARCH_CACHE_SLOTS 32
#define MF_SEARCH_CACHE_TTL_SEC 60

typedef struct {
    char                 keyword[128];
    time_t               cached_at;
    int                  count;
    market_search_item_t items[MF_SEARCH_MAX_ITEMS];
} search_cache_entry_t;

static pthread_mutex_t      g_search_cache_mutex = PTHREAD_MUTEX_INITIALIZER;
static search_cache_entry_t g_search_cache[MF_SEARCH_CACHE_SLOTS];
static size_t               g_search_cache_next = 0;

static void
trim_keyword(const char* in, char* out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!in) {
        return;
    }
    while (*in && isspace((unsigned char)*in)) {
        in++;
    }
    size_t len = strlen(in);
    while (len > 0 && isspace((unsigned char)in[len - 1])) {
        len--;
    }
    if (len >= cap) {
        len = cap - 1;
    }
    if (len > 0) {
        memcpy(out, in, len);
    }
    out[len] = '\0';
}

static bool
all_digits_range(const char* s, size_t len)
{
    if (!s || len == 0) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

void
quote_search_select_drivers(const char* keyword,
                            bool*       use_eastmoney,
                            bool*       use_tencent,
                            bool*       use_crypto,
                            bool*       use_coingecko,
                            bool*       use_yahoo)
{
    char kw[128];
    trim_keyword(keyword, kw, sizeof(kw));
    size_t len = strlen(kw);

    bool has_non_ascii = false;
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)kw[i] >= 0x80) {
            has_non_ascii = true;
            break;
        }
    }

    bool is_cn_code = (len == 6 && all_digits_range(kw, 6)) ||
                      (len == 8 &&
                       (strncasecmp(kw, "sh", 2) == 0 || strncasecmp(kw, "sz", 2) == 0 ||
                        strncasecmp(kw, "bj", 2) == 0 || strncasecmp(kw, "jj", 2) == 0) &&
                       all_digits_range(kw + 2, 6));

    bool is_hk_code = (len == 5 && all_digits_range(kw, 5)) ||
                      ((len == 6 || len == 7) && strncasecmp(kw, "hk", 2) == 0 &&
                       all_digits_range(kw + 2, len - 2));

    bool looks_gold = (strstr(kw, "黄金") != NULL || strstr(kw, "金") != NULL ||
                       strcasestr(kw, "gold") != NULL || strcasestr(kw, "AU99") != NULL ||
                       strcasestr(kw, "AUTD") != NULL);

    if (use_tencent) {
        *use_tencent = true;
    }
    if (use_eastmoney) {
        *use_eastmoney = is_cn_code || has_non_ascii || looks_gold;
    }
    if (use_crypto) {
        *use_crypto = !is_cn_code && !is_hk_code;
    }
    if (use_coingecko) {
        *use_coingecko = !is_cn_code && !is_hk_code && !has_non_ascii;
    }
    if (use_yahoo) {
        *use_yahoo = !is_cn_code && !is_hk_code;
    }
}

void
quote_search_cache_clear(void)
{
    pthread_mutex_lock(&g_search_cache_mutex);
    memset(g_search_cache, 0, sizeof(g_search_cache));
    g_search_cache_next = 0;
    pthread_mutex_unlock(&g_search_cache_mutex);
}

static int
search_cache_lookup(const char* kw, market_search_item_t* out_items, int max_items)
{
    time_t now = time(NULL);
    int    hit_count = -1;
    pthread_mutex_lock(&g_search_cache_mutex);
    for (size_t i = 0; i < MF_SEARCH_CACHE_SLOTS; i++) {
        const search_cache_entry_t* e = &g_search_cache[i];
        if (e->keyword[0] && e->count > 0 && (now - e->cached_at) >= 0 &&
            (now - e->cached_at) < MF_SEARCH_CACHE_TTL_SEC && strcasecmp(e->keyword, kw) == 0) {
            int n = e->count < max_items ? e->count : max_items;
            memcpy(out_items, e->items, (size_t)n * sizeof(market_search_item_t));
            hit_count = n;
            break;
        }
    }
    pthread_mutex_unlock(&g_search_cache_mutex);
    return hit_count;
}

static void
search_cache_store(const char* kw, const market_search_item_t* items, int count)
{
    if (!kw || !kw[0] || !items || count <= 0) {
        return;
    }
    int    n = count < MF_SEARCH_MAX_ITEMS ? count : MF_SEARCH_MAX_ITEMS;
    time_t now = time(NULL);

    pthread_mutex_lock(&g_search_cache_mutex);
    size_t slot = MF_SEARCH_CACHE_SLOTS;
    for (size_t i = 0; i < MF_SEARCH_CACHE_SLOTS; i++) {
        if (g_search_cache[i].keyword[0] && strcasecmp(g_search_cache[i].keyword, kw) == 0) {
            slot = i;
            break;
        }
    }
    if (slot == MF_SEARCH_CACHE_SLOTS) {
        slot = g_search_cache_next;
        g_search_cache_next = (g_search_cache_next + 1) % MF_SEARCH_CACHE_SLOTS;
    }
    search_cache_entry_t* e = &g_search_cache[slot];
    snprintf(e->keyword, sizeof(e->keyword), "%s", kw);
    e->cached_at = now;
    e->count = n;
    memcpy(e->items, items, (size_t)n * sizeof(market_search_item_t));
    pthread_mutex_unlock(&g_search_cache_mutex);
}

typedef struct {
    quote_driver_t*      driver;
    const char*          keyword;
    int                  limit;
    int                  found;
    market_search_item_t items[MF_SEARCH_MAX_ITEMS];
} search_worker_ctx_t;

static void*
search_worker_thread(void* arg)
{
    search_worker_ctx_t* ctx = (search_worker_ctx_t*)arg;
    if (ctx && ctx->driver && ctx->driver->search && ctx->limit > 0) {
        int n = ctx->driver->search(ctx->keyword, ctx->items, ctx->limit);
        ctx->found = n > 0 ? (n < ctx->limit ? n : ctx->limit) : 0;
    }
    return NULL;
}

static bool
search_item_exists(const market_search_item_t* arr, int count, const market_search_item_t* cand)
{
    for (int i = 0; i < count; i++) {
        if (strcasecmp(arr[i].symbol, cand->symbol) == 0 &&
            strcmp(arr[i].source, cand->source) == 0) {
            return true;
        }
    }
    return false;
}

int
quote_engine_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    if (!keyword || !keyword[0] || !out_items || max_items <= 0) {
        return 0;
    }

    char kw[128];
    trim_keyword(keyword, kw, sizeof(kw));
    if (!kw[0]) {
        return 0;
    }

    if (market_mock_enabled()) {
        return market_mock_search(kw, out_items, max_items);
    }

    int cached = search_cache_lookup(kw, out_items, max_items);
    if (cached >= 0) {
        return cached;
    }

    bool use_em = false, use_tc = false, use_cr = false, use_cg = false, use_yh = false;
    quote_search_select_drivers(kw, &use_em, &use_tc, &use_cr, &use_cg, &use_yh);

    int limit = max_items < MF_SEARCH_MAX_ITEMS ? max_items : MF_SEARCH_MAX_ITEMS;

    /* Canonical merge order: eastmoney -> tencent -> crypto -> coingecko -> yahoo */
    struct {
        bool            enabled;
        quote_driver_t* driver;
        bool            async;
    } plan[5] = {
        {use_em, get_eastmoney_driver(), true },
        {use_tc, get_tencent_driver(),   true },
        {use_cr, get_crypto_driver(),    false},
        {use_cg, get_coingecko_driver(), true },
        {use_yh, get_yahoo_driver(),     true },
    };

    search_worker_ctx_t ctxs[5];
    memset(ctxs, 0, sizeof(ctxs));
    pthread_t threads[5];
    bool      started[5] = {false};

    for (int i = 0; i < 5; i++) {
        if (!plan[i].enabled || !plan[i].driver || !plan[i].driver->search) {
            continue;
        }
        ctxs[i].driver = plan[i].driver;
        ctxs[i].keyword = kw;
        ctxs[i].limit = limit;
        if (plan[i].async) {
            if (pthread_create(&threads[i], NULL, search_worker_thread, &ctxs[i]) == 0) {
                started[i] = true;
            } else {
                search_worker_thread(&ctxs[i]);
            }
        }
    }

    /* Run fast in-memory crypto search inline while network threads are in flight */
    for (int i = 0; i < 5; i++) {
        if (plan[i].enabled && !plan[i].async && plan[i].driver && plan[i].driver->search) {
            search_worker_thread(&ctxs[i]);
        }
    }

    for (int i = 0; i < 5; i++) {
        if (started[i]) {
            pthread_join(threads[i], NULL);
        }
    }

    market_search_item_t merged[MF_SEARCH_MAX_ITEMS];
    int                  total_found = 0;
    for (int i = 0; i < 5 && total_found < limit; i++) {
        for (int j = 0; j < ctxs[i].found && total_found < limit; j++) {
            const market_search_item_t* item = &ctxs[i].items[j];
            if (!item->symbol[0] || search_item_exists(merged, total_found, item)) {
                continue;
            }
            merged[total_found++] = *item;
        }
    }

    if (total_found > 0) {
        search_cache_store(kw, merged, total_found);
        memcpy(out_items, merged, (size_t)total_found * sizeof(market_search_item_t));
    }
    return total_found;
}
