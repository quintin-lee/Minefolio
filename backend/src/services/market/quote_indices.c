#include "common/pool_fwd.h"
#include "services/market/quote_engine.h"
#include "services/market/quote_driver.h"
#include "services/market/driver_mock.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "core/financial/analytics.h"
#include "core/scheduler/scheduler_events.h"
#include "csilk/csilk.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define INDICES_CACHE_TTL_SEC 60
#define MAX_PRESET_INDICES 16

typedef struct {
    const char* symbol;
    const char* name;
    const char* category;
    const char* flag;
    const char* currency;
    const char* source;
    double      def_price;
    double      def_change;
} preset_index_t;

static const preset_index_t g_preset_indices[] = {
    {"sh000001", "上证指数", "cn",     "🇨🇳", "CNY", "stock_cn",  3285.40,  0.78 },
    {"sz399001", "深证成指", "cn",     "🇨🇳", "CNY", "stock_cn",  10550.20, 0.52 },
    {"sz399006", "创业板指", "cn",     "🇨🇳", "CNY", "stock_cn",  2188.60,  1.15 },
    {"sh000300", "沪深300",    "cn",     "🇨🇳", "CNY", "stock_cn",  3920.10,  0.65 },
    {"hkHSI",    "恒生指数", "hk",     "🇭🇰", "HKD", "stock_hk",  20630.00, -0.25},
    {"hkHSTECH", "恒生科技", "hk",     "🇭🇰", "HKD", "stock_hk",  4520.50,  0.42 },
    {"^GSPC",    "标普 500",   "us",     "🇺🇸", "USD", "index",     5864.67,  0.42 },
    {"^IXIC",    "纳斯达克", "us",     "🇺🇸", "USD", "index",     18373.61, -0.18},
    {"^DJI",     "道琼斯",    "us",     "🇺🇸", "USD", "index",     43065.22, 0.35 },
    {"^N225",    "日经 225",   "global", "🇯🇵", "JPY", "index",     39180.30, 0.88 },
    {"^GDAXI",   "德国 DAX",   "global", "🇩🇪", "EUR", "index",     19580.40, 0.21 },
    {"^FTSE",    "英国富时", "global", "🇬🇧", "GBP", "index",     8240.10,  -0.05},
    {"BTC-USD",  "比特币",    "crypto", "🪙",     "USD", "crypto",    67800.00, 2.45 },
    {"ETH-USD",  "以太坊",    "crypto", "🪙",     "USD", "crypto",    2640.00,  1.82 },
    {"GC=F",     "黄金现货", "crypto", "🪙",     "USD", "commodity", 2680.50,  0.38 },
};

static struct {
    pthread_mutex_t lock;
    pthread_mutex_t refresh_lock; /* 串行化刷新（HTTP）本身，避免并发刷新重复拉取 */
    time_t              last_updated;
    global_index_item_t items[MAX_PRESET_INDICES];
    bool                item_is_live[MAX_PRESET_INDICES];
    int                 count;
    market_clock_item_t clocks[8];
    int                 clock_count;
    uint64_t generation; /* 单调代数：刷新完成后自增，读路径据此判断是否需刷新 */
} g_indices_cache = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .refresh_lock = PTHREAD_MUTEX_INITIALIZER,
    .last_updated = 0,
    .item_is_live = {false},
    .count = 0,
    .clock_count = 0,
    .generation = 0,
};

static const char*
get_market_clock_id(const char* category, const char* symbol)
{
    if (strcmp(category, "cn") == 0) {
        return "SSE_SZSE";
    }
    if (strcmp(category, "hk") == 0) {
        return "HKEX";
    }
    if (strcmp(category, "us") == 0) {
        return "NYSE";
    }
    if (strcmp(symbol, "^N225") == 0) {
        return "TSE";
    }
    if (strcmp(symbol, "^GDAXI") == 0 || strcmp(symbol, "^FTSE") == 0) {
        return "LSE";
    }
    return NULL; /* crypto 7x24 */
}

static bool
is_market_active(const char* market_id, const market_clock_item_t* clocks, int clock_count)
{
    if (!market_id) {
        return true; /* crypto / continuous */
    }
    for (int i = 0; i < clock_count; i++) {
        if (strcmp(clocks[i].market, market_id) == 0) {
            return (strcmp(clocks[i].status, "open") == 0 || strcmp(clocks[i].status, "pre") == 0);
        }
    }
    return false;
}

static void
populate_ohlc_sparkline(double  prev_close,
                        double  open_price,
                        double  high_price,
                        double  low_price,
                        double  curr,
                        double  change_pct,
                        double* out_spark,
                        int*    out_count)
{
    if (!out_spark || !out_count) {
        return;
    }
    double raw[5];
    int    n = 0;
    if (prev_close > 0.0) {
        raw[n++] = prev_close;
    }
    if (open_price > 0.0) {
        raw[n++] = open_price;
    }
    if (change_pct >= 0.0) {
        if (low_price > 0.0) {
            raw[n++] = low_price;
        }
        if (high_price > 0.0) {
            raw[n++] = high_price;
        }
    } else {
        if (high_price > 0.0) {
            raw[n++] = high_price;
        }
        if (low_price > 0.0) {
            raw[n++] = low_price;
        }
    }
    if (curr > 0.0) {
        raw[n++] = curr;
    }

    int out_n = 0;
    for (int i = 0; i < n && out_n < 12; i++) {
        if (out_n == 0 || raw[i] != out_spark[out_n - 1]) {
            out_spark[out_n++] = raw[i];
        }
    }
    if (out_n == 1 && curr > 0.0) {
        out_spark[out_n++] = curr;
    }
    *out_count = out_n;
}

static bool
indices_cache_is_stale_locked(time_t now)
{
    return (g_indices_cache.count == 0) ||
           ((now - g_indices_cache.last_updated) > INDICES_CACHE_TTL_SEC);
}

static int
find_cached_index_pos_by_symbol(const global_index_item_t* items, int count, const char* symbol)
{
    if (!items || count <= 0 || !symbol) {
        return -1;
    }
    for (int i = 0; i < count; i++) {
        if (strcmp(items[i].symbol, symbol) == 0 && items[i].current_price > 0) {
            return i;
        }
    }
    return -1;
}

/* 计算并回填指数缓存：在锁外做 HTTP 拉取（避免阻塞读路径），
   全部 15 条指数拉取完成后一次性持锁原子替换缓存，刷新期间读路径继续服务完整旧数据（stale-while-revalidate）。
   并发调用方须以 refresh_lock 串行化本函数（见 refresh_indices_cache_offlock）。 */
static void
refresh_indices_cache_offlock_impl(bool force_all)
{
    time_t              now = time(NULL);
    market_clock_item_t local_clocks[8];
    int                 local_clock_count = 0;
    quote_engine_calc_market_clocks(now, local_clocks, 8, &local_clock_count);

    int                 n = (int)(sizeof(g_preset_indices) / sizeof(g_preset_indices[0]));
    global_index_item_t local_items[MAX_PRESET_INDICES];
    bool                local_is_live[MAX_PRESET_INDICES] = {false};
    int                 local_count = 0;

    global_index_item_t prev_items[MAX_PRESET_INDICES];
    bool                prev_is_live[MAX_PRESET_INDICES] = {false};
    int                 prev_count = 0;
    pthread_mutex_lock(&g_indices_cache.lock);
    prev_count = g_indices_cache.count;
    if (prev_count > MAX_PRESET_INDICES) {
        prev_count = MAX_PRESET_INDICES;
    }
    if (prev_count > 0) {
        memcpy(prev_items, g_indices_cache.items, sizeof(global_index_item_t) * (size_t)prev_count);
        memcpy(prev_is_live, g_indices_cache.item_is_live, sizeof(bool) * (size_t)prev_count);
    }
    pthread_mutex_unlock(&g_indices_cache.lock);

    int active_attempted = 0;
    int active_succeeded = 0;

    for (int i = 0; i < n && local_count < MAX_PRESET_INDICES; i++) {
        const char* mkt =
            get_market_clock_id(g_preset_indices[i].category, g_preset_indices[i].symbol);
        bool active = is_market_active(mkt, local_clocks, local_clock_count);

        int prev_idx =
            find_cached_index_pos_by_symbol(prev_items, prev_count, g_preset_indices[i].symbol);
        bool has_live_prev = (prev_idx >= 0 && prev_is_live[prev_idx]);

        /* 休市期间若尚未抓到过真实收盘行情（或显式 force_all），仍抓一次真实最新收盘报价 */
        bool should_fetch = force_all || active || !has_live_prev;
        if (should_fetch) {
            active_attempted++;
        }

        /* 锁外做 HTTP 拉取，避免长时间持有读缓存锁阻塞读路径 */
        market_quote_t q;
        memset(&q, 0, sizeof(q));
        bool fetched = (should_fetch &&
                        quote_engine_fetch_quote(
                            g_preset_indices[i].symbol, g_preset_indices[i].source, &q) == 0 &&
                        q.current_price > 0);
        if (fetched) {
            active_succeeded++;
        } else if (prev_idx >= 0) {
            local_is_live[local_count] = prev_is_live[prev_idx];
            local_items[local_count++] = prev_items[prev_idx];
            continue;
        }

        global_index_item_t item;
        memset(&item, 0, sizeof(item));
        strncpy(item.symbol, g_preset_indices[i].symbol, sizeof(item.symbol) - 1);
        strncpy(item.name, g_preset_indices[i].name, sizeof(item.name) - 1);
        strncpy(item.category, g_preset_indices[i].category, sizeof(item.category) - 1);
        strncpy(item.region_flag, g_preset_indices[i].flag, sizeof(item.region_flag) - 1);
        strncpy(item.currency, g_preset_indices[i].currency, sizeof(item.currency) - 1);

        if (fetched) {
            item.current_price = q.current_price;
            item.change_percent = q.change_percent;
            if (q.quote_time[0]) {
                snprintf(item.quote_time, sizeof(item.quote_time), "%s", q.quote_time);
            } else {
                struct tm tm_q;
                localtime_r(&now, &tm_q);
                strftime(item.quote_time, sizeof(item.quote_time), "%Y-%m-%d %H:%M:%S", &tm_q);
            }

            if (q.prev_close > 0.0 && q.change_amount != 0.0) {
                item.change_amount = q.change_amount;
                item.prev_close = q.prev_close;
            } else if (q.prev_close > 0.0) {
                item.prev_close = q.prev_close;
                item.change_amount = q.current_price - q.prev_close;
            } else if (q.change_amount != 0.0) {
                item.change_amount = q.change_amount;
                item.prev_close = q.current_price - q.change_amount;
            } else {
                double denom = 1.0 + item.change_percent / 100.0;
                item.change_amount =
                    (denom != 0.0) ? (item.current_price * (item.change_percent / 100.0) / denom)
                                   : 0.0;
                item.prev_close = item.current_price - item.change_amount;
            }

            item.open_price = q.open_price > 0.0 ? q.open_price : item.prev_close;
            item.high_price =
                q.high_price > 0.0
                    ? q.high_price
                    : (item.current_price > item.open_price ? item.current_price : item.open_price);
            item.low_price =
                q.low_price > 0.0
                    ? q.low_price
                    : (item.current_price < item.open_price ? item.current_price : item.open_price);

            if (q.sparkline_count >= 2) {
                int cnt = q.sparkline_count > 12 ? 12 : q.sparkline_count;
                for (int s = 0; s < cnt; s++) {
                    item.sparkline[s] = q.sparkline[s];
                }
                item.sparkline_count = cnt;
            } else if (has_live_prev && prev_items[prev_idx].sparkline_count >= 2) {
                int pcnt = prev_items[prev_idx].sparkline_count;
                if (pcnt > 12) {
                    pcnt = 12;
                }
                for (int s = 0; s < pcnt; s++) {
                    item.sparkline[s] = prev_items[prev_idx].sparkline[s];
                }
                if (item.sparkline[pcnt - 1] != item.current_price) {
                    if (pcnt < 12) {
                        item.sparkline[pcnt++] = item.current_price;
                    } else {
                        memmove(item.sparkline, item.sparkline + 1, sizeof(double) * 11);
                        item.sparkline[11] = item.current_price;
                    }
                }
                item.sparkline_count = pcnt;
            } else {
                populate_ohlc_sparkline(item.prev_close,
                                        item.open_price,
                                        item.high_price,
                                        item.low_price,
                                        item.current_price,
                                        item.change_percent,
                                        item.sparkline,
                                        &item.sparkline_count);
            }
            local_is_live[local_count] = true;
        } else {
            /* 未取到真实行情时仅在内存兜底展示，标记为非实时（不覆盖数据库真实行） */
            item.current_price = g_preset_indices[i].def_price;
            item.change_percent = g_preset_indices[i].def_change;
            struct tm tm_q;
            localtime_r(&now, &tm_q);
            strftime(item.quote_time, sizeof(item.quote_time), "%Y-%m-%d %H:%M:%S", &tm_q);

            double denom = 1.0 + item.change_percent / 100.0;
            item.change_amount =
                (denom != 0.0) ? (item.current_price * (item.change_percent / 100.0) / denom) : 0.0;
            item.prev_close = item.current_price - item.change_amount;
            item.open_price = item.prev_close;
            item.high_price =
                item.current_price > item.open_price ? item.current_price : item.open_price;
            item.low_price =
                item.current_price < item.open_price ? item.current_price : item.open_price;
            populate_ohlc_sparkline(item.prev_close,
                                    item.open_price,
                                    item.high_price,
                                    item.low_price,
                                    item.current_price,
                                    item.change_percent,
                                    item.sparkline,
                                    &item.sparkline_count);
            local_is_live[local_count] = false;
        }

        local_items[local_count++] = item;
    }

    time_t finished_at = time(NULL);
    pthread_mutex_lock(&g_indices_cache.lock);
    if (prev_count > 0 && active_attempted > 0 && active_succeeded == 0) {
        memcpy(g_indices_cache.clocks,
               local_clocks,
               sizeof(market_clock_item_t) * (size_t)local_clock_count);
        g_indices_cache.clock_count = local_clock_count;
    } else {
        memcpy(
            g_indices_cache.items, local_items, sizeof(global_index_item_t) * (size_t)local_count);
        memcpy(g_indices_cache.item_is_live, local_is_live, sizeof(bool) * (size_t)local_count);
        g_indices_cache.count = local_count;
        memcpy(g_indices_cache.clocks,
               local_clocks,
               sizeof(market_clock_item_t) * (size_t)local_clock_count);
        g_indices_cache.clock_count = local_clock_count;
        g_indices_cache.last_updated = finished_at;
        g_indices_cache.generation++;
    }
    pthread_mutex_unlock(&g_indices_cache.lock);
}

/* 须在持有 g_indices_cache.refresh_lock 时调用：双重检查缓存是否仍陈旧后再刷新。 */
static void
refresh_indices_cache_if_stale_locked(void)
{
    pthread_mutex_lock(&g_indices_cache.lock);
    bool still_stale = indices_cache_is_stale_locked(time(NULL));
    pthread_mutex_unlock(&g_indices_cache.lock);
    if (still_stale) {
        refresh_indices_cache_offlock_impl(false);
    }
}

/* 串行化入口：以 refresh_lock 保护 refresh_indices_cache_offlock_impl，
   避免多个线程重复拉取 HTTP。 */
static void
refresh_indices_cache_offlock(bool force_all)
{
    pthread_mutex_lock(&g_indices_cache.refresh_lock);
    refresh_indices_cache_offlock_impl(force_all);
    pthread_mutex_unlock(&g_indices_cache.refresh_lock);
}

static int
quote_engine_sync_indices_to_db_internal(csilk_db_pool_t* pool, bool force_all)
{
    if (!pool) {
        return -1;
    }

    /* 串行化指数刷新（HTTP），避免并发同步任务重复拉取 */
    refresh_indices_cache_offlock(force_all);

    time_t              now = time(NULL);
    market_clock_item_t clocks[8];
    int                 clock_count = 0;
    quote_engine_calc_market_clocks(now, clocks, 8, &clock_count);

    int n = (int)(sizeof(g_preset_indices) / sizeof(g_preset_indices[0]));
    for (int i = 0; i < n; i++) {
        const char* mkt =
            get_market_clock_id(g_preset_indices[i].category, g_preset_indices[i].symbol);
        if (!is_market_active(mkt, clocks, clock_count)) {
            scheduler_event_publish_market_closed(mkt);
        }
    }

    global_index_item_t snapshot[MAX_PRESET_INDICES];
    bool                snapshot_live[MAX_PRESET_INDICES] = {false};
    int                 snapshot_count = 0;

    pthread_mutex_lock(&g_indices_cache.lock);
    snapshot_count = g_indices_cache.count;
    if (snapshot_count > MAX_PRESET_INDICES) {
        snapshot_count = MAX_PRESET_INDICES;
    }
    if (snapshot_count > 0) {
        memcpy(
            snapshot, g_indices_cache.items, sizeof(global_index_item_t) * (size_t)snapshot_count);
        memcpy(snapshot_live, g_indices_cache.item_is_live, sizeof(bool) * (size_t)snapshot_count);
    }
    pthread_mutex_unlock(&g_indices_cache.lock);

    for (int i = 0; i < snapshot_count; i++) {
        /* 仅将真实拉取成功的行情落库，绝不用硬编码兜底值覆盖数据库已有真实数据 */
        if (!snapshot_live[i] || snapshot[i].current_price <= 0) {
            continue;
        }

        const global_index_item_t* item = &snapshot[i];
        char                       sp_json[512];
        size_t                     off = 0;
        sp_json[off++] = '[';
        int sp_cnt = item->sparkline_count;
        if (sp_cnt > 12) {
            sp_cnt = 12;
        }
        for (int s = 0; s < sp_cnt; s++) {
            int w = snprintf(sp_json + off,
                             sizeof(sp_json) - off,
                             "%s%.2f",
                             s > 0 ? "," : "",
                             item->sparkline[s]);
            if (w < 0 || (size_t)w >= sizeof(sp_json) - off - 2) {
                break;
            }
            off += (size_t)w;
        }
        sp_json[off++] = ']';
        sp_json[off] = '\0';

        mf_market_repo_upsert_index(pool,
                                    item->symbol,
                                    item->name,
                                    item->category,
                                    item->region_flag,
                                    item->current_price,
                                    item->change_amount,
                                    item->change_percent,
                                    item->prev_close,
                                    item->open_price,
                                    item->high_price,
                                    item->low_price,
                                    item->currency,
                                    item->quote_time,
                                    sp_json);

        if (item->current_price > 0.0) {
            char price_date[16] = {0};
            if (strlen(item->quote_time) >= 10 && item->quote_time[4] == '-' &&
                item->quote_time[7] == '-') {
                memcpy(price_date, item->quote_time, 10);
                price_date[10] = '\0';
            } else {
                time_t    now = time(NULL);
                struct tm tm_now;
                localtime_r(&now, &tm_now);
                strftime(price_date, sizeof(price_date), "%Y-%m-%d", &tm_now);
            }
            mf_market_repo_upsert_index_history(pool,
                                                item->symbol,
                                                price_date,
                                                item->current_price,
                                                item->prev_close,
                                                item->currency);
        }
    }

    return 0;
}

int
quote_engine_sync_indices_to_db(csilk_db_pool_t* pool)
{
    return quote_engine_sync_indices_to_db_internal(pool, false);
}

int
quote_engine_force_sync_indices_to_db(csilk_db_pool_t* pool)
{
    return quote_engine_sync_indices_to_db_internal(pool, true);
}

int
quote_engine_get_indices(const char*          category,
                         global_index_item_t* out_indices,
                         int                  max_indices,
                         int*                 out_count,
                         market_clock_item_t* out_clocks,
                         int                  max_clocks,
                         int*                 out_clock_count)
{
    if (!out_indices || max_indices <= 0 || !out_count) {
        return -1;
    }

    /* 读路径：陈旧时才触发刷新，且刷新在锁外进行（stale-while-revalidate），
       持锁仅做数据拷贝，不再阻塞于 HTTP。 */
    pthread_mutex_lock(&g_indices_cache.lock);
    time_t now = time(NULL);
    bool   has_cached = (g_indices_cache.count > 0);
    bool   stale = indices_cache_is_stale_locked(now);
    pthread_mutex_unlock(&g_indices_cache.lock);

    if (stale) {
        if (has_cached) {
            if (pthread_mutex_trylock(&g_indices_cache.refresh_lock) == 0) {
                refresh_indices_cache_if_stale_locked();
                pthread_mutex_unlock(&g_indices_cache.refresh_lock);
            }
        } else {
            pthread_mutex_lock(&g_indices_cache.refresh_lock);
            refresh_indices_cache_if_stale_locked();
            pthread_mutex_unlock(&g_indices_cache.refresh_lock);
        }
    }

    pthread_mutex_lock(&g_indices_cache.lock);

    if (out_clocks && out_clock_count && max_clocks >= g_indices_cache.clock_count) {
        memcpy(out_clocks,
               g_indices_cache.clocks,
               sizeof(market_clock_item_t) * g_indices_cache.clock_count);
        *out_clock_count = g_indices_cache.clock_count;
    }

    int matched = 0;
    for (int i = 0; i < g_indices_cache.count && matched < max_indices; i++) {
        if (!category || !category[0] || strcmp(category, "all") == 0 ||
            strcmp(g_indices_cache.items[i].category, category) == 0) {
            out_indices[matched++] = g_indices_cache.items[i];
        }
    }
    *out_count = matched;

    pthread_mutex_unlock(&g_indices_cache.lock);
    return 0;
}

static const char*
infer_index_source_type(const char* symbol)
{
    if (!symbol) {
        return "index";
    }
    if (strncmp(symbol, "sh", 2) == 0 || strncmp(symbol, "sz", 2) == 0) {
        return "stock_cn";
    }
    if (strncmp(symbol, "hk", 2) == 0) {
        return "stock_hk";
    }
    return "index";
}

static const char*
infer_index_currency(const char* symbol)
{
    if (!symbol) {
        return "CNY";
    }
    if (strncmp(symbol, "sh", 2) == 0 || strncmp(symbol, "sz", 2) == 0) {
        return "CNY";
    }
    if (strncmp(symbol, "hk", 2) == 0) {
        return "HKD";
    }
    return "USD";
}

const char*
quote_engine_lookup_index_name(const char* symbol)
{
    if (!symbol || !symbol[0]) {
        return "";
    }
    static const struct {
        const char* symbol;
        const char* name;
    } k_names[] = {
        {"sh000300", "沪深300"},
        {"sh000001", "上证指数"},
        {"sz399001", "深证成指"},
        {"sz399006", "创业板指"},
        {"^GSPC", "标普 500"},
        {"^IXIC", "纳斯达克"},
        {"^DJI", "道琼斯"},
        {"hkHSI", "恒生指数"},
        {"hkHSTECH", "恒生科技"},
    };
    for (size_t i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++) {
        if (strcmp(k_names[i].symbol, symbol) == 0) {
            return k_names[i].name;
        }
    }
    return symbol;
}

int
quote_engine_ensure_index_history(csilk_db_pool_t*       pool,
                                  const char* symbol,
                                  const char* start_date,
                                  const char* end_date,
                                  bool        allow_backfill)
{
    if (!pool || !symbol || !symbol[0] || !start_date || !end_date) {
        return -1;
    }

    csilk_json_t* existing = mf_market_repo_get_index_history(pool, symbol, start_date, end_date);
    size_t        n        = existing ? csilk_json_array_size(existing) : 0;
    bool          covered  = false;
    if (n >= 2) {
        csilk_json_t* first = csilk_json_array_get(existing, 0);
        csilk_json_t* last  = csilk_json_array_get(existing, n - 1);
        const char*   fd    = csilk_json_get_string(first, "price_date");
        const char*   ld    = csilk_json_get_string(last, "price_date");
        if (fd && ld) {
            int head_gap = 0;
            int tail_gap = 0;
            if (mf_analytics_date_diff_days(start_date, fd, &head_gap) == 0 &&
                mf_analytics_date_diff_days(ld, end_date, &tail_gap) == 0) {
                if (head_gap <= 14 && tail_gap <= 7) {
                    covered = true;
                }
            }
        }
    }
    if (existing) {
        csilk_json_free(existing);
    }

    if (covered || !allow_backfill) {
        return 0;
    }

    const int             k_max_bars = 1024;
    market_history_bar_t* bars = (market_history_bar_t*)calloc((size_t)k_max_bars, sizeof(*bars));
    if (!bars) {
        return -1;
    }

    int         fetched     = 0;
    const char* source_type = infer_index_source_type(symbol);
    const char* fallback_cur = infer_index_currency(symbol);
    int         rc =
        quote_engine_fetch_history(symbol, source_type, start_date, end_date, bars, k_max_bars, &fetched);
    if (rc == 0 && fetched > 0) {
        for (int i = 0; i < fetched; i++) {
            if (bars[i].date[0] && bars[i].close_price > 0.0) {
                mf_market_repo_upsert_index_history(
                    pool,
                    symbol,
                    bars[i].date,
                    bars[i].close_price,
                    bars[i].prev_close,
                    bars[i].currency[0] ? bars[i].currency : fallback_cur);
            }
        }
    }

    free(bars);
    return 0;
}
