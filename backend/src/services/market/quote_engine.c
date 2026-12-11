#include "services/market/quote_engine.h"
#include "services/market/quote_driver.h"
#include "services/market/driver_mock.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "core/scheduler/scheduler_events.h"
#include "common/http_safety.h"
#include "csilk/csilk.h"
#include <curl/curl.h>

#include <pthread.h>
#include <stdatomic.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static char            g_market_proxy[256] = {0};
static pthread_mutex_t g_proxy_mutex = PTHREAD_MUTEX_INITIALIZER;
static atomic_bool     g_quote_stop = false;

void
quote_engine_request_stop(void)
{
    atomic_store(&g_quote_stop, true);
}

void
quote_engine_reset_stop(void)
{
    atomic_store(&g_quote_stop, false);
}

static int
quote_curl_xferinfo_cb(
    void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
    (void)clientp;
    (void)dltotal;
    (void)dlnow;
    (void)ultotal;
    (void)ulnow;
    return atomic_load(&g_quote_stop) ? 1 : 0;
}

void
quote_engine_set_proxy(const char* proxy)
{
    pthread_mutex_lock(&g_proxy_mutex);
    if (proxy) {
        strncpy(g_market_proxy, proxy, sizeof(g_market_proxy) - 1);
        g_market_proxy[sizeof(g_market_proxy) - 1] = '\0';
    } else {
        g_market_proxy[0] = '\0';
    }
    pthread_mutex_unlock(&g_proxy_mutex);
}

const char*
quote_engine_get_proxy(void)
{
    _Thread_local static char tls_proxy[256];
    pthread_mutex_lock(&g_proxy_mutex);
    strncpy(tls_proxy, g_market_proxy, sizeof(tls_proxy) - 1);
    tls_proxy[sizeof(tls_proxy) - 1] = '\0';
    pthread_mutex_unlock(&g_proxy_mutex);
    return tls_proxy;
}

typedef struct {
    char location[2049];
} quote_header_state_t;

static size_t
quote_header_location_cb(char* buffer, size_t size, size_t nitems, void* userdata)
{
    size_t                total = size * nitems;
    quote_header_state_t* state = (quote_header_state_t*)userdata;
    if (!state || total < 9) {
        return total;
    }
    if (strncasecmp(buffer, "location:", 9) == 0) {
        const char* p = buffer + 9;
        size_t      rem = total - 9;
        while (rem > 0 && (*p == ' ' || *p == '\t')) {
            p++;
            rem--;
        }
        while (rem > 0 && (p[rem - 1] == '\r' || p[rem - 1] == '\n' || p[rem - 1] == ' ' ||
                           p[rem - 1] == '\t')) {
            rem--;
        }
        if (rem > 0 && rem < sizeof(state->location)) {
            memcpy(state->location, p, rem);
            state->location[rem] = '\0';
        } else if (rem >= sizeof(state->location)) {
            state->location[0] = '\0';
        }
    }
    return total;
}

static bool
quote_resolve_redirect_url(const char* current_url,
                           const char* location,
                           char*       out_url,
                           size_t      out_cap)
{
    if (!current_url || !location || !location[0] || !out_url || out_cap == 0) {
        return false;
    }
    if (strncasecmp(location, "http://", 7) == 0 || strncasecmp(location, "https://", 8) == 0) {
        int n = snprintf(out_url, out_cap, "%s", location);
        return n > 0 && (size_t)n < out_cap;
    }
    if (location[0] == '/' && location[1] == '/') {
        const char* scheme_end = strstr(current_url, "://");
        if (!scheme_end) {
            return false;
        }
        size_t scheme_len = (size_t)(scheme_end - current_url) + 1; /* include ':' */
        int    n = snprintf(out_url, out_cap, "%.*s%s", (int)scheme_len, current_url, location);
        return n > 0 && (size_t)n < out_cap;
    }
    /* Reject non-http(s) explicit schemes like file://, gopher://, etc. */
    const char* colon = strchr(location, ':');
    const char* slash = strchr(location, '/');
    const char* qmark = strchr(location, '?');
    if (colon && (!slash || colon < slash) && (!qmark || colon < qmark)) {
        return false;
    }
    if (location[0] == '/') {
        const char* p = strstr(current_url, "://");
        if (!p) {
            return false;
        }
        const char* host_end = strchr(p + 3, '/');
        size_t      len = host_end ? (size_t)(host_end - current_url) : strlen(current_url);
        int         n = snprintf(out_url, out_cap, "%.*s%s", (int)len, current_url, location);
        return n > 0 && (size_t)n < out_cap;
    }
    if (location[0] == '?') {
        const char* qpos = strchr(current_url, '?');
        size_t      base_len = qpos ? (size_t)(qpos - current_url) : strlen(current_url);
        int         n = snprintf(out_url, out_cap, "%.*s%s", (int)base_len, current_url, location);
        return n > 0 && (size_t)n < out_cap;
    }
    const char* scheme_end = strstr(current_url, "://");
    if (!scheme_end) {
        return false;
    }
    const char* qpos = strchr(current_url, '?');
    size_t      path_end = qpos ? (size_t)(qpos - current_url) : strlen(current_url);
    const char* last_slash = NULL;
    for (size_t i = (size_t)(scheme_end - current_url) + 3; i < path_end; i++) {
        if (current_url[i] == '/') {
            last_slash = &current_url[i];
        }
    }
    if (!last_slash) {
        int n = snprintf(out_url, out_cap, "%.*s/%s", (int)path_end, current_url, location);
        return n > 0 && (size_t)n < out_cap;
    }
    size_t dir_len = (size_t)(last_slash - current_url) + 1;
    int    n = snprintf(out_url, out_cap, "%.*s%s", (int)dir_len, current_url, location);
    return n > 0 && (size_t)n < out_cap;
}

char*
quote_engine_http_get(const char* url, const char* proxy, int timeout_sec, size_t* out_len)
{
    if (!url || atomic_load(&g_quote_stop) || strlen(url) > 2048) {
        return NULL;
    }

    char        local_proxy[256] = {0};
    const char* px = NULL;
    if (proxy && proxy[0]) {
        px = proxy;
    } else {
        pthread_mutex_lock(&g_proxy_mutex);
        if (g_market_proxy[0]) {
            strncpy(local_proxy, g_market_proxy, sizeof(local_proxy) - 1);
            px = local_proxy;
        }
        pthread_mutex_unlock(&g_proxy_mutex);
    }

    char current_url[2049];
    snprintf(current_url, sizeof(current_url), "%s", url);

    const int max_hops = 3;
    for (int hop = 0; hop <= max_hops; hop++) {
        if (atomic_load(&g_quote_stop)) {
            return NULL;
        }

        char resolve_entry[320] = {0};
        if (mf_http_validate_and_resolve_url(
                current_url, 2048, false, (px && px[0]), resolve_entry, sizeof(resolve_entry)) !=
            0) {
            return NULL;
        }

        CURL* curl = curl_easy_init();
        if (!curl) {
            return NULL;
        }

        mf_curl_buf_t buf = {.data = NULL, .size = 0, .cap = 0, .max_bytes = MF_CURL_MAX_4MB};
        quote_header_state_t hdr_state = {0};
        struct curl_slist*   resolve_list =
            mf_http_curl_apply_security(curl, resolve_entry, px, false);
        curl_easy_setopt(curl, CURLOPT_URL, current_url);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, quote_curl_xferinfo_cb);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_sec > 0 ? (long)timeout_sec : 3L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, mf_curl_bounded_write_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, quote_header_location_cb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hdr_state);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "Mozilla/5.0 (Windows NT 10.0; Win64; x64)");

        /* SSL / TLS Verification: strict peer and host verification by default */
        long verify_peer = 1L;
        long verify_host = 2L;

        const char* insecure_env = getenv("MINEFOLIO_ALLOW_INSECURE_SSL");
        if (insecure_env &&
            (strcmp(insecure_env, "1") == 0 || strcasecmp(insecure_env, "true") == 0)) {
            verify_peer = 0L;
            verify_host = 0L;
            static atomic_bool s_warned_insecure_ssl = false;
            if (!atomic_exchange(&s_warned_insecure_ssl, true)) {
                fprintf(stderr,
                        "[SECURITY WARNING] quote_engine: Insecure SSL verification is explicitly "
                        "enabled via MINEFOLIO_ALLOW_INSECURE_SSL!\n");
            }
        }
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, verify_peer);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, verify_host);

        /* Optional custom CA bundle path (e.g. for enterprise proxy or self-hosted CA) */
        const char* custom_ca = getenv("MINEFOLIO_CA_BUNDLE");
        if (!custom_ca || !custom_ca[0]) {
            custom_ca = getenv("SSL_CERT_FILE");
        }
        if (custom_ca && custom_ca[0]) {
            curl_easy_setopt(curl, CURLOPT_CAINFO, custom_ca);
        }

        if (px && px[0]) {
            curl_easy_setopt(curl, CURLOPT_PROXY, px);
        }

        CURLcode res = curl_easy_perform(curl);
        long     http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        if (resolve_list) {
            curl_slist_free_all(resolve_list);
        }
        curl_easy_cleanup(curl);

        if (res != CURLE_OK) {
            free(buf.data);
            return NULL;
        }

        if (http_code == 301 || http_code == 302 || http_code == 303 || http_code == 307 ||
            http_code == 308) {
            free(buf.data);
            if (!hdr_state.location[0] || hop == max_hops) {
                return NULL;
            }
            char next_url[2049];
            if (!quote_resolve_redirect_url(
                    current_url, hdr_state.location, next_url, sizeof(next_url))) {
                return NULL;
            }
            snprintf(current_url, sizeof(current_url), "%s", next_url);
            continue;
        }

        if (http_code < 200 || http_code >= 400) {
            free(buf.data);
            return NULL;
        }

        if (out_len) {
            *out_len = buf.size;
        }
        return buf.data;
    }

    return NULL;
}

int
quote_engine_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    if (!keyword || !keyword[0] || !out_items || max_items <= 0) {
        return 0;
    }

    if (market_mock_enabled()) {
        return market_mock_search(keyword, out_items, max_items);
    }

    int total_found = 0;

    quote_driver_t* drivers[] = {get_eastmoney_driver(),
                                 get_tencent_driver(),
                                 get_crypto_driver(),
                                 get_coingecko_driver(),
                                 get_yahoo_driver(),
                                 NULL};

    for (int d = 0; drivers[d] != NULL && total_found < max_items; d++) {
        quote_driver_t* drv = drivers[d];
        if (drv->search) {
            int remaining = max_items - total_found;
            int n = drv->search(keyword, out_items + total_found, remaining);
            if (n > 0) {
                total_found += n;
            }
        }
    }

    return total_found;
}

static bool
driver_matches_source(const quote_driver_t* drv, const char* source_type)
{
    if (!drv || !source_type || !source_type[0]) {
        return false;
    }
    if (strcmp(drv->source_type, source_type) == 0 || strcmp(drv->name, source_type) == 0) {
        return true;
    }
    if (strcmp(drv->source_type, "crypto") == 0 &&
        (strcasecmp(source_type, "binance") == 0 || strcasecmp(source_type, "okx") == 0)) {
        return true;
    }
    if (strcmp(drv->source_type, "coingecko") == 0 &&
        (strcasecmp(source_type, "coingecko") == 0)) {
        return true;
    }
    if (strcmp(drv->source_type, "stock_cn") == 0 &&
        (strcasecmp(source_type, "stock_hk") == 0 || strcasecmp(source_type, "stock_us") == 0 ||
         strcasecmp(source_type, "tencent") == 0)) {
        return true;
    }
    if (strcmp(drv->source_type, "fund_cn") == 0 &&
        (strcasecmp(source_type, "fund") == 0 || strcasecmp(source_type, "eastmoney") == 0 ||
         strcasecmp(source_type, "commodity_cn") == 0 ||
         strcasecmp(source_type, "gold_cn") == 0)) {
        return true;
    }
    if (strcmp(drv->source_type, "yahoo") == 0 &&
        (strcasecmp(source_type, "forex") == 0 || strcasecmp(source_type, "commodity") == 0 ||
         strcasecmp(source_type, "index") == 0)) {
        return true;
    }
    return false;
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

int
quote_engine_fetch_quote(const char* symbol, const char* source_type, market_quote_t* out_quote)
{
    if (!symbol || !symbol[0] || !out_quote) {
        return -1;
    }

    if (atomic_load(&g_quote_stop)) {
        return -1;
    }

    if (market_mock_enabled()) {
        return market_mock_fetch_single(symbol, out_quote);
    }

    quote_driver_t* em = get_eastmoney_driver();
    quote_driver_t* tc = get_tencent_driver();
    quote_driver_t* cr = get_crypto_driver();
    quote_driver_t* cg = get_coingecko_driver();
    quote_driver_t* yh = get_yahoo_driver();

    quote_driver_t* order[8] = {NULL};
    int             n_order = 0;
    bool            sge_gold = symbol_looks_sge_gold(symbol);

    /* 按品种特性区分路由：黄金只走 SGE K线（em 内含 sina 兜底），
     * 6位纯数字按来源区分基金/股票，避免 6位股票代码被 fundgz/jj 错误吞掉 */
    if (sge_gold) {
        order[n_order++] = em;
    } else if (symbol_looks_pure_6digits(symbol)) {
        if (source_type && source_type[0] && driver_matches_source(tc, source_type)) {
            order[n_order++] = tc;
            order[n_order++] = em;
        } else {
            order[n_order++] = em;
            order[n_order++] = tc;
        }
    } else if (source_type && source_type[0]) {
        quote_driver_t* candidates[5] = {em, tc, cr, cg, yh};
        for (int d = 0; d < 5; d++) {
            if (driver_matches_source(candidates[d], source_type)) {
                order[n_order++] = candidates[d];
            }
        }
        if (n_order == 0) {
            /* 未知来源：保持旧的默认顺序 */
            order[n_order++] = em;
            order[n_order++] = tc;
            order[n_order++] = cr;
            order[n_order++] = cg;
            order[n_order++] = yh;
        }
    } else {
        order[n_order++] = em;
        order[n_order++] = tc;
        order[n_order++] = cr;
        order[n_order++] = cg;
        order[n_order++] = yh;
    }

    /* 兜底补全：主顺序失败后再试未列出的驱动（去重，避免重复 HTTP） */
    quote_driver_t* fallback[5] = {em, tc, cr, cg, yh};
    for (int d = 0; d < 5; d++) {
        if (d == 0 && sge_gold) {
            continue; /* 黄金不兜底：tencent/crypto/yahoo 无 SGE 行情 */
        }
        bool listed = false;
        for (int i = 0; i < n_order; i++) {
            if (order[i] == fallback[d]) {
                listed = true;
                break;
            }
        }
        if (!listed) {
            order[n_order++] = fallback[d];
        }
    }

    for (int i = 0; i < n_order; i++) {
        quote_driver_t* drv = order[i];
        if (drv && drv->fetch_single && drv->fetch_single(symbol, out_quote) == 0) {
            if (out_quote->change_percent >= 5.0 || out_quote->change_percent <= -5.0) {
                scheduler_event_publish_price_spike(0, symbol, out_quote->change_percent);
            }
            return 0;
        }
    }

    return -1;
}

int
quote_engine_fetch_history(const char*           symbol,
                           const char*           source_type,
                           const char*           start_date,
                           const char*           end_date,
                           market_history_bar_t* out_bars,
                           int                   max_bars,
                           int*                  out_count)
{
    if (!symbol || !symbol[0] || !out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    *out_count = 0;

    if (atomic_load(&g_quote_stop)) {
        return -1;
    }

    if (market_mock_enabled()) {
        return market_mock_fetch_history(
            symbol, start_date, end_date, out_bars, max_bars, out_count);
    }

    quote_driver_t* em = get_eastmoney_driver();
    quote_driver_t* tc = get_tencent_driver();
    quote_driver_t* cg = get_coingecko_driver();
    quote_driver_t* yh = get_yahoo_driver();

    quote_driver_t* order[5] = {NULL};
    int             n_order = 0;

    if (symbol_looks_sge_gold(symbol) ||
        (source_type && source_type[0] && driver_matches_source(em, source_type))) {
        order[n_order++] = em;
        order[n_order++] = tc;
        order[n_order++] = yh;
    } else if (source_type && source_type[0] && driver_matches_source(cg, source_type)) {
        order[n_order++] = cg;
        order[n_order++] = yh;
    } else if (source_type && source_type[0] && driver_matches_source(tc, source_type)) {
        order[n_order++] = tc;
        order[n_order++] = yh;
    } else if (source_type && source_type[0] && driver_matches_source(yh, source_type)) {
        order[n_order++] = yh;
        order[n_order++] = tc;
    } else if (symbol_looks_pure_6digits(symbol)) {
        order[n_order++] = em;
        order[n_order++] = tc;
        order[n_order++] = yh;
    } else if (strncasecmp(symbol, "sh", 2) == 0 || strncasecmp(symbol, "sz", 2) == 0 ||
               strncasecmp(symbol, "bj", 2) == 0 || strncasecmp(symbol, "hk", 2) == 0 ||
               strcasestr(symbol, ".HK") != NULL || strcasestr(symbol, ".SH") != NULL ||
               strcasestr(symbol, ".SZ") != NULL) {
        order[n_order++] = tc;
        order[n_order++] = yh;
    } else {
        order[n_order++] = yh;
        order[n_order++] = cg;
        order[n_order++] = tc;
        order[n_order++] = em;
    }

    for (int i = 0; i < n_order; i++) {
        quote_driver_t* drv = order[i];
        if (!drv || !drv->fetch_history) {
            continue;
        }
        int cnt = 0;
        if (drv->fetch_history(symbol, start_date, end_date, out_bars, max_bars, &cnt) == 0 &&
            cnt > 0) {
            *out_count = cnt;
            return 0;
        }
    }

    return -1;
}

int
quote_engine_test_connection(const char* proxy, char* out_msg, size_t msg_cap, int* out_latency_ms)
{
    if (market_mock_enabled()) {
        return market_mock_test_connection(out_msg, msg_cap, out_latency_ms);
    }

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);

    /* Test Tencent market quote for standard index (sh000001) */
    size_t len = 0;
    char*  data = quote_engine_http_get("https://qt.gtimg.cn/q=sh000001", proxy, 5, &len);

    clock_gettime(CLOCK_MONOTONIC, &end);
    long ms = (end.tv_sec - start.tv_sec) * 1000 + (end.tv_nsec - start.tv_nsec) / 1000000;
    if (out_latency_ms) {
        *out_latency_ms = (int)ms;
    }

    if (data && len > 0) {
        free(data);
        if (out_msg) {
            snprintf(out_msg, msg_cap, "行情网络畅通，延迟 %ld ms", ms);
        }
        return 0;
    }

    if (out_msg) {
        snprintf(out_msg, msg_cap, "连接行情服务器超时或失败");
    }
    return -1;
}

static int
nth_sunday_mday(int year, int mon0, int nth)
{
    struct tm t = {0};
    t.tm_year = year - 1900;
    t.tm_mon = mon0;
    t.tm_mday = 1;
    timegm(&t);
    int first_sun = 1 + (7 - t.tm_wday) % 7;
    return first_sun + (nth - 1) * 7;
}

static int
last_sunday_mday(int year, int mon0)
{
    struct tm t = {0};
    t.tm_year = (mon0 == 11) ? (year + 1 - 1900) : (year - 1900);
    t.tm_mon = (mon0 + 1) % 12;
    t.tm_mday = 1;
    time_t    next_first = timegm(&t);
    time_t    last_day = next_first - 86400;
    struct tm lt;
    gmtime_r(&last_day, &lt);
    return lt.tm_mday - lt.tm_wday;
}

static bool
is_us_dst_utc(time_t utc)
{
    struct tm u;
    gmtime_r(&utc, &u);
    int year = u.tm_year + 1900;

    struct tm start_tm = {0};
    start_tm.tm_year = u.tm_year;
    start_tm.tm_mon = 2;  /* March */
    start_tm.tm_mday = nth_sunday_mday(year, 2, 2);
    start_tm.tm_hour = 7; /* 02:00 EST (UTC-5) = 07:00 UTC */
    time_t dst_start = timegm(&start_tm);

    struct tm end_tm = {0};
    end_tm.tm_year = u.tm_year;
    end_tm.tm_mon = 10; /* November */
    end_tm.tm_mday = nth_sunday_mday(year, 10, 1);
    end_tm.tm_hour = 6; /* 02:00 EDT (UTC-4) = 06:00 UTC */
    time_t dst_end = timegm(&end_tm);

    return utc >= dst_start && utc < dst_end;
}

static bool
is_eu_dst_utc(time_t utc)
{
    struct tm u;
    gmtime_r(&utc, &u);
    int year = u.tm_year + 1900;

    struct tm start_tm = {0};
    start_tm.tm_year = u.tm_year;
    start_tm.tm_mon = 2;  /* March */
    start_tm.tm_mday = last_sunday_mday(year, 2);
    start_tm.tm_hour = 1; /* 01:00 UTC */
    time_t dst_start = timegm(&start_tm);

    struct tm end_tm = {0};
    end_tm.tm_year = u.tm_year;
    end_tm.tm_mon = 9;  /* October */
    end_tm.tm_mday = last_sunday_mday(year, 9);
    end_tm.tm_hour = 1; /* 01:00 UTC */
    time_t dst_end = timegm(&end_tm);

    return utc >= dst_start && utc < dst_end;
}

int
quote_engine_calc_market_clocks(time_t               now,
                                market_clock_item_t* out_clocks,
                                int                  max_clocks,
                                int*                 out_count)
{
    if (!out_clocks || max_clocks < 5 || !out_count) {
        return -1;
    }

    int london_offset = is_eu_dst_utc(now) ? 1 : 0;
    int ny_offset = is_us_dst_utc(now) ? -4 : -5;

    struct {
        const char* market;
        const char* name;
        const char* tz;
        int         tz_offset_hours;
        int         open_h1, open_m1, close_h1, close_m1;
        int         open_h2, open_m2, close_h2, close_m2;
        int         pre_h, pre_m;
    } configs[] = {
        {"SSE_SZSE", "A股 (沪深)", "Asia/Shanghai",    8,             9, 30, 11, 30, 13, 0,  15, 0, 9, 15},
        {"HKEX",     "港股",        "Asia/Hong_Kong",   8,             9, 30, 12, 0,  13, 0,  16, 0, 9, 0 },
        {"TSE",      "东京",        "Asia/Tokyo",       9,             9, 0,  11, 30, 12, 30, 15, 0, 8, 30},
        {"LSE",      "伦敦",        "Europe/London",    london_offset, 8, 0,  16, 30, 0,  0,  0,  0, 7, 0 },
        {"NYSE",     "美股",        "America/New_York", ny_offset,     9, 30, 16, 0,  0,  0,  0,  0, 4, 0 },
    };

    *out_count = 5;
    for (int i = 0; i < 5; i++) {
        market_clock_item_t* c = &out_clocks[i];
        memset(c, 0, sizeof(*c));
        strncpy(c->market, configs[i].market, sizeof(c->market) - 1);
        strncpy(c->name, configs[i].name, sizeof(c->name) - 1);
        strncpy(c->timezone, configs[i].tz, sizeof(c->timezone) - 1);
        snprintf(c->open_time,
                 sizeof(c->open_time),
                 "%02d:%02d",
                 configs[i].open_h1,
                 configs[i].open_m1);
        snprintf(c->close_time,
                 sizeof(c->close_time),
                 "%02d:%02d",
                 configs[i].close_h2 > 0 ? configs[i].close_h2 : configs[i].close_h1,
                 configs[i].close_h2 > 0 ? configs[i].close_m2 : configs[i].close_m1);

        time_t    local_t = now + configs[i].tz_offset_hours * 3600;
        struct tm tm_loc;
        gmtime_r(&local_t, &tm_loc);

        int weekday = tm_loc.tm_wday; /* 0=周日, 6=周六 */
        int minutes = tm_loc.tm_hour * 60 + tm_loc.tm_min;

        if (weekday == 0 || weekday == 6) {
            strncpy(c->status, "closed", sizeof(c->status) - 1);
            continue;
        }

        int m_open1 = configs[i].open_h1 * 60 + configs[i].open_m1;
        int m_close1 = configs[i].close_h1 * 60 + configs[i].close_m1;
        int m_open2 = configs[i].open_h2 * 60 + configs[i].open_m2;
        int m_close2 = configs[i].close_h2 * 60 + configs[i].close_m2;
        int m_pre = configs[i].pre_h * 60 + configs[i].pre_m;

        bool is_open = (minutes >= m_open1 && minutes <= m_close1);
        if (!is_open && configs[i].open_h2 > 0) {
            is_open = (minutes >= m_open2 && minutes <= m_close2);
        }

        if (is_open) {
            strncpy(c->status, "open", sizeof(c->status) - 1);
        } else if (minutes >= m_pre && minutes < m_open1) {
            strncpy(c->status, "pre", sizeof(c->status) - 1);
        } else {
            strncpy(c->status, "closed", sizeof(c->status) - 1);
        }
    }

    return 0;
}
