#include "services/market/quote_driver.h"
#include "services/market/quote_engine.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
tencent_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    if (!keyword || !keyword[0] || !out_items || max_items <= 0) {
        return 0;
    }

    char url[512];
    snprintf(url, sizeof(url), "https://smartbox.gtimg.cn/s3/?t=all&q=%s", keyword);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 3, &len);
    if (!body || len == 0) {
        free(body);
        return 0;
    }

    int found = driver_tencent_parse_search(body, out_items, max_items);
    free(body);
    return found;
}

static int
tencent_fetch_single(const char* symbol, market_quote_t* out_quote)
{
    if (!symbol || !symbol[0] || !out_quote) {
        return -1;
    }

    char norm_sym[64];
    driver_tencent_normalize_symbol(symbol, norm_sym, sizeof(norm_sym));

    char url[256];
    snprintf(url, sizeof(url), "https://qt.gtimg.cn/q=%s", norm_sym);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 5, &len);
    if (!body || len == 0) {
        return -1;
    }

    int res = driver_tencent_parse_line(body, out_quote);
    if (res == 0) {
        strncpy(out_quote->symbol, symbol, sizeof(out_quote->symbol) - 1);
    }
    free(body);
    return res;
}

static int
tencent_fetch_batch(const char** symbols, int count, market_quote_t* out_quotes, int* out_count)
{
    if (!symbols || count <= 0 || !out_quotes || !out_count) {
        return -1;
    }

    char   query[2048] = {0};
    size_t qlen = 0;
    for (int i = 0; i < count; i++) {
        char norm[64];
        driver_tencent_normalize_symbol(symbols[i], norm, sizeof(norm));
        if (qlen >= sizeof(query) - 1) {
            break;
        }
        int written = snprintf(query + qlen, sizeof(query) - qlen, "%s%s", i > 0 ? "," : "", norm);
        if (written < 0) {
            break;
        }
        if ((size_t)written >= sizeof(query) - qlen) {
            qlen = sizeof(query) - 1;
            break;
        }
        qlen += (size_t)written;
    }

    char url[2560];
    snprintf(url, sizeof(url), "https://qt.gtimg.cn/q=%s", query);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 8, &len);
    if (!body || len == 0) {
        return -1;
    }

    int   parsed_count = 0;
    char* saveptr = NULL;
    char* line = strtok_r(body, ";", &saveptr);
    while (line && parsed_count < count) {
        while (*line == '\r' || *line == '\n' || *line == ' ') {
            line++;
        }
        if (*line) {
            market_quote_t q;
            if (driver_tencent_parse_line(line, &q) == 0) {
                out_quotes[parsed_count++] = q;
            }
        }
        line = strtok_r(NULL, ";", &saveptr);
    }

    free(body);
    *out_count = parsed_count;
    return parsed_count > 0 ? 0 : -1;
}

static int
tencent_fetch_history_key(const char*           key,
                          const char*           currency,
                          const char*           start_date,
                          const char*           end_date,
                          market_history_bar_t* out_bars,
                          int                   max_bars,
                          int*                  out_count)
{
    int  limit = max_bars > 0 && max_bars < 1100 ? max_bars : 1100;
    char url[512];
    snprintf(url,
             sizeof(url),
             "https://web.ifzq.gtimg.cn/appstock/app/fqkline/get?param=%s,day,%s,%s,%d,",
             key,
             (start_date && start_date[0]) ? start_date : "",
             (end_date && end_date[0]) ? end_date : "",
             limit);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 8, &len);
    if (!body || len == 0) {
        return -1;
    }
    int rc = driver_tencent_parse_kline_json(
        body, key, currency, start_date, end_date, out_bars, max_bars, out_count);
    free(body);
    return rc;
}

static int
tencent_fetch_history(const char*           symbol,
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

    char norm_sym[64];
    driver_tencent_normalize_symbol(symbol, norm_sym, sizeof(norm_sym));
    if (!norm_sym[0] || strncmp(norm_sym, "jj", 2) == 0) {
        return -1;
    }

    const char* cur = "CNY";
    if (strncmp(norm_sym, "hk", 2) == 0) {
        cur = "HKD";
    } else if (strncmp(norm_sym, "us", 2) == 0) {
        cur = "USD";
    }

    if (strncmp(norm_sym, "us", 2) == 0 && strchr(norm_sym, '.') == NULL) {
        static const char* const us_suffixes[] = {".OQ", ".N", ".AM", ""};
        for (int i = 0; i < 4; i++) {
            char cand[80];
            snprintf(cand, sizeof(cand), "%s%s", norm_sym, us_suffixes[i]);
            if (tencent_fetch_history_key(
                    cand, cur, start_date, end_date, out_bars, max_bars, out_count) == 0 &&
                *out_count > 0) {
                return 0;
            }
        }
        return -1;
    }

    return tencent_fetch_history_key(
        norm_sym, cur, start_date, end_date, out_bars, max_bars, out_count);
}

static const char* const k_tencent_aliases[] = {"stock_hk", "stock_us", NULL};

static quote_driver_t g_tencent_driver = {
    .name = "tencent",
    .source_type = "stock_cn",
    .description = "腾讯行情 (中港股票)",
    .source_aliases = k_tencent_aliases,
    .search_async = true,
    .allow_fallback = true,
    .default_priority = 20,
    .history_priority = 30,
    .supports_search_hints = NULL,
    .search = tencent_search,
    .fetch_single = tencent_fetch_single,
    .fetch_batch = tencent_fetch_batch,
    .fetch_history = tencent_fetch_history,
};

quote_driver_t*
get_tencent_driver(void)
{
    return &g_tencent_driver;
}
