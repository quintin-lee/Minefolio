#include "services/market/quote_driver.h"
#include "services/market/quote_engine.h"
#include "csilk/csilk.h"
#include "common/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <time.h>

static void
normalize_yahoo_symbol(const char* raw_in, char* out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!raw_in || !raw_in[0]) {
        return;
    }
    char in[64];
    driver_trim_symbol(raw_in, in, sizeof(in));
    if (!in[0]) {
        return;
    }
    if (strncasecmp(in, "us", 2) == 0 && isalpha((unsigned char)in[2])) {
        const char* dot = strchr(in + 2, '.');
        if (dot) {
            snprintf(out, out_cap, "%.*s", (int)(dot - (in + 2)), in + 2);
        } else {
            snprintf(out, out_cap, "%s", in + 2);
        }
        return;
    }
    if (strncasecmp(in, "hk", 2) == 0 && isdigit((unsigned char)in[2])) {
        const char* p = in + 2;
        if (strlen(p) == 5 && p[0] == '0') {
            p++;
        }
        snprintf(out, out_cap, "%s.HK", p);
        return;
    }
    if (strncasecmp(in, "sh", 2) == 0 && strlen(in + 2) == 6 && isdigit((unsigned char)in[2])) {
        snprintf(out, out_cap, "%s.SS", in + 2);
        return;
    }
    if ((strncasecmp(in, "sz", 2) == 0 || strncasecmp(in, "bj", 2) == 0) && strlen(in + 2) == 6 &&
        isdigit((unsigned char)in[2])) {
        snprintf(out, out_cap, "%s.%s", in + 2, strncasecmp(in, "sz", 2) == 0 ? "SZ" : "BJ");
        return;
    }
    const char* dot = strchr(in, '.');
    if (dot) {
        int         clen = (int)(dot - in);
        const char* suf = dot + 1;
        if (strcasecmp(suf, "SH") == 0) {
            snprintf(out, out_cap, "%.*s.SS", clen, in);
            return;
        }
        if (strcasecmp(suf, "US") == 0) {
            snprintf(out, out_cap, "%.*s", clen, in);
            return;
        }
        if (strcasecmp(suf, "HK") == 0 && clen == 5 && in[0] == '0') {
            snprintf(out, out_cap, "%.*s.HK", clen - 1, in + 1);
            return;
        }
    }
    snprintf(out, out_cap, "%s", in);
}

static struct {
    const char* symbol;
    const char* name;
    const char* source;
    const char* desc;
    const char* currency;
} g_yahoo_presets[] = {
    {"USDCNY=X", "美元/人民币汇率 (USD/CNY)", "forex",     "外汇汇率", "CNY"},
    {"HKDCNY=X", "港币/人民币汇率 (HKD/CNY)", "forex",     "外汇汇率", "CNY"},
    {"EURCNY=X", "欧元/人民币汇率 (EUR/CNY)", "forex",     "外汇汇率", "CNY"},
    {"JPYCNY=X", "日元/人民币汇率 (JPY/CNY)", "forex",     "外汇汇率", "CNY"},
    {"GBPCNY=X", "英镑/人民币汇率 (GBP/CNY)", "forex",     "外汇汇率", "CNY"},
    {"GC=F",     "黄金期货 (Gold Futures)",   "commodity", "大宗商品", "USD"},
    {"SI=F",     "白银期货 (Silver Futures)", "commodity", "大宗商品", "USD"},
    {"CL=F",     "原油期货 (Crude Oil WTI)",  "commodity", "大宗商品", "USD"},
    {"^GSPC",    "标普500指数 (S&P 500)",     "index",     "全球指数", "USD"},
    {"^IXIC",    "纳斯达克综合指数 (NASDAQ)", "index",     "全球指数", "USD"},
    {"^DJI",     "道琼斯工业平均指数 (DJI)",  "index",     "全球指数", "USD"},
    {"^N225",    "日经225指数 (Nikkei 225)",  "index",     "全球指数", "JPY"},
    {"^HSI",     "恒生指数 (Hang Seng)",      "index",     "全球指数", "HKD"},
    {NULL,       NULL,                        NULL,        NULL,       NULL }
};

static int
yahoo_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    if (!keyword || !keyword[0] || !out_items || max_items <= 0) {
        return 0;
    }

    int found = 0;

    /* 1. Check built-in preset keywords */
    char   kw_upper[64];
    size_t klen = strlen(keyword);
    if (klen >= sizeof(kw_upper)) {
        klen = sizeof(kw_upper) - 1;
    }
    for (size_t i = 0; i < klen; i++) {
        kw_upper[i] = toupper((unsigned char)keyword[i]);
    }
    kw_upper[klen] = '\0';

    for (int i = 0; g_yahoo_presets[i].symbol != NULL && found < max_items; i++) {
        const char* sym = g_yahoo_presets[i].symbol;
        const char* name = g_yahoo_presets[i].name;
        if (strstr(sym, kw_upper) != NULL || strstr(name, keyword) != NULL) {
            market_search_item_t* res = &out_items[found];
            strncpy(res->symbol, sym, sizeof(res->symbol) - 1);
            strncpy(res->name, name, sizeof(res->name) - 1);
            strncpy(res->source, g_yahoo_presets[i].source, sizeof(res->source) - 1);
            strncpy(res->currency, g_yahoo_presets[i].currency, sizeof(res->currency) - 1);
            strncpy(res->market_desc, g_yahoo_presets[i].desc, sizeof(res->market_desc) - 1);
            res->current_price = 0.0;
            found++;
        }
    }

    /* 2. If space remaining, query Yahoo Finance search API */
    if (found < max_items) {
        char url[512];
        snprintf(
            url,
            sizeof(url),
            "https://query2.finance.yahoo.com/v1/finance/search?q=%s&quotesCount=8&newsCount=0",
            keyword);

        size_t len = 0;
        char*  body = quote_engine_http_get(url, NULL, 3, &len);
        if (body && len > 0) {
            csilk_json_t* root = csilk_json_parse(body);
            free(body);
            if (root) {
                csilk_json_t* quotes = csilk_json_get(root, "quotes");
                if (quotes && csilk_json_is_array(quotes)) {
                    size_t n = csilk_json_array_size(quotes);
                    for (size_t i = 0; i < n && found < max_items; i++) {
                        csilk_json_t* q = csilk_json_array_get(quotes, i);
                        const char*   sym = csilk_json_get_string(q, "symbol");
                        const char*   sname = csilk_json_get_string(q, "shortname");
                        const char*   lname = csilk_json_get_string(q, "longname");
                        const char*   qtype = csilk_json_get_string(q, "quoteType");
                        if (!sym || !sym[0]) {
                            continue;
                        }

                        /* Avoid duplicate if already in found list */
                        bool dup = false;
                        for (int j = 0; j < found; j++) {
                            if (strcmp(out_items[j].symbol, sym) == 0) {
                                dup = true;
                                break;
                            }
                        }
                        if (dup) {
                            continue;
                        }

                        market_search_item_t* res = &out_items[found];
                        strncpy(res->symbol, sym, sizeof(res->symbol) - 1);
                        const char* disp_name = sname ? sname : (lname ? lname : sym);
                        strncpy(res->name, disp_name, sizeof(res->name) - 1);
                        strncpy(res->source, "yahoo", sizeof(res->source) - 1);
                        snprintf(res->market_desc,
                                 sizeof(res->market_desc),
                                 "Yahoo %s",
                                 qtype ? qtype : "");
                        res->current_price = 0.0;
                        strncpy(res->currency, "USD", sizeof(res->currency) - 1);
                        found++;
                    }
                }
                csilk_json_free(root);
            }
        }
    }

    return found;
}

void
driver_yahoo_encode_symbol(const char* symbol, char* out_buf, size_t out_cap)
{
    if (!out_buf || out_cap == 0) {
        return;
    }
    out_buf[0] = '\0';
    if (!symbol) {
        return;
    }
    static const char hex[] = "0123456789ABCDEF";
    size_t            j = 0;
    for (size_t i = 0; symbol[i] && j + 1 < out_cap; i++) {
        unsigned char c = (unsigned char)symbol[i];
        if (isalnum(c) || c == '.' || c == '_' || c == '-') {
            out_buf[j++] = (char)c;
        } else {
            if (j + 3 >= out_cap) {
                break;
            }
            out_buf[j++] = '%';
            out_buf[j++] = hex[(c >> 4) & 0xF];
            out_buf[j++] = hex[c & 0xF];
        }
    }
    out_buf[j] = '\0';
}

int
driver_yahoo_parse_chart_json(const char*     body,
                              const char*     fallback_symbol,
                              market_quote_t* out_quote)
{
    if (!body || !out_quote) {
        return -1;
    }

    csilk_json_t* root = csilk_json_parse(body);
    if (!root) {
        return -1;
    }

    csilk_json_t* chart = csilk_json_get(root, "chart");
    if (!chart) {
        csilk_json_free(root);
        return -1;
    }
    csilk_json_t* result = csilk_json_get(chart, "result");
    if (!result || !csilk_json_is_array(result) || csilk_json_array_size(result) == 0) {
        csilk_json_free(root);
        return -1;
    }

    csilk_json_t* item0 = csilk_json_array_get(result, 0);
    csilk_json_t* meta = csilk_json_get(item0, "meta");
    if (!meta) {
        csilk_json_free(root);
        return -1;
    }

    double price = db_get_num(meta, "regularMarketPrice");
    if (price <= 0) {
        price = db_get_num(meta, "chartPreviousClose");
    }
    if (price <= 0) {
        csilk_json_free(root);
        return -1;
    }

    double prev_close = db_get_num(meta, "chartPreviousClose");
    if (prev_close <= 0) {
        prev_close = db_get_num(meta, "previousClose");
    }

    double        change_pct = 0.0;
    double        change_amt = 0.0;
    csilk_json_t* pct_node = csilk_json_get(meta, "regularMarketChangePercent");
    if (pct_node && !csilk_json_is_null(pct_node)) {
        change_pct = db_get_num(meta, "regularMarketChangePercent");
        double denom = 1.0 + change_pct / 100.0;
        if (fabs(denom) > 1e-9) {
            change_amt = price * (change_pct / 100.0) / denom;
        }
        if (prev_close <= 0 || fabs((price - prev_close) - change_amt) > fabs(price) * 0.005) {
            prev_close = price - change_amt;
        } else {
            change_amt = price - prev_close;
        }
    } else if (prev_close > 0) {
        change_amt = price - prev_close;
        change_pct = (change_amt / prev_close) * 100.0;
    }

    double high_price = db_get_num(meta, "regularMarketDayHigh");
    double low_price = db_get_num(meta, "regularMarketDayLow");
    double open_price = 0.0;

    double spark_raw[256];
    int    spark_raw_cnt = 0;

    csilk_json_t* indicators = csilk_json_get(item0, "indicators");
    csilk_json_t* quotes = indicators ? csilk_json_get_array(indicators, "quote") : NULL;
    csilk_json_t* q0 = (quotes && csilk_json_is_array(quotes) && csilk_json_array_size(quotes) > 0)
                           ? csilk_json_array_get(quotes, 0)
                           : NULL;
    if (q0) {
        csilk_json_t* opens = csilk_json_get_array(q0, "open");
        if (opens && csilk_json_is_array(opens)) {
            size_t on = csilk_json_array_size(opens);
            for (size_t i = 0; i < on; i++) {
                csilk_json_t* vnode = csilk_json_array_get(opens, i);
                if (vnode && !csilk_json_is_null(vnode)) {
                    double v = csilk_json_as_double(vnode, 0.0);
                    if (v > 0.0) {
                        open_price = v;
                        break;
                    }
                }
            }
        }

        csilk_json_t* closes = csilk_json_get_array(q0, "close");
        if (closes && csilk_json_is_array(closes)) {
            size_t cn = csilk_json_array_size(closes);
            for (size_t i = 0; i < cn && spark_raw_cnt < 256; i++) {
                csilk_json_t* vnode = csilk_json_array_get(closes, i);
                if (vnode && !csilk_json_is_null(vnode)) {
                    double v = csilk_json_as_double(vnode, 0.0);
                    if (v > 0.0) {
                        spark_raw[spark_raw_cnt++] = v;
                    }
                }
            }
        }
    }

    const char* cur = csilk_json_get_string(meta, "currency");
    const char* sname = csilk_json_get_string(meta, "shortName");
    const char* sym = csilk_json_get_string(meta, "symbol");
    double      reg_time = db_get_num(meta, "regularMarketTime");

    memset(out_quote, 0, sizeof(*out_quote));
    strncpy(out_quote->symbol,
            sym ? sym : (fallback_symbol ? fallback_symbol : ""),
            sizeof(out_quote->symbol) - 1);
    strncpy(out_quote->name,
            sname ? sname : (sym ? sym : (fallback_symbol ? fallback_symbol : "")),
            sizeof(out_quote->name) - 1);
    strncpy(out_quote->source, "yahoo", sizeof(out_quote->source) - 1);
    out_quote->current_price = price;
    out_quote->change_amount = change_amt;
    out_quote->change_percent = change_pct;
    out_quote->prev_close = prev_close;
    out_quote->open_price = open_price > 0.0 ? open_price : prev_close;
    out_quote->high_price = high_price;
    out_quote->low_price = low_price;
    strncpy(out_quote->currency, cur ? cur : "USD", sizeof(out_quote->currency) - 1);

    if (spark_raw_cnt > 0) {
        if (spark_raw_cnt <= 12) {
            for (int i = 0; i < spark_raw_cnt; i++) {
                out_quote->sparkline[i] = spark_raw[i];
            }
            out_quote->sparkline_count = spark_raw_cnt;
        } else {
            for (int i = 0; i < 12; i++) {
                int idx = (i * (spark_raw_cnt - 1)) / 11;
                out_quote->sparkline[i] = spark_raw[idx];
            }
            out_quote->sparkline_count = 12;
        }
    }

    const csilk_json_t* gmt_node = csilk_json_get(meta, "gmtoffset");
    time_t              qt_ts = reg_time > 0.0 ? (time_t)reg_time : time(NULL);
    struct tm           tm_now;
    if (gmt_node && csilk_json_is_number(gmt_node)) {
        int64_t gmtoffset = db_get_int(meta, "gmtoffset");
        time_t  loc_ts = (time_t)((int64_t)qt_ts + gmtoffset);
        gmtime_r(&loc_ts, &tm_now);
    } else {
        localtime_r(&qt_ts, &tm_now);
    }
    strftime(out_quote->quote_time, sizeof(out_quote->quote_time), "%Y-%m-%d %H:%M:%S", &tm_now);
    mf_extract_ymd(out_quote->quote_time, out_quote->nav_date);
    out_quote->is_estimated = false;

    csilk_json_free(root);
    return 0;
}

int
driver_yahoo_parse_history_json(const char*           body,
                                const char*           start_date,
                                const char*           end_date,
                                market_history_bar_t* out_bars,
                                int                   max_bars,
                                int*                  out_count)
{
    if (!body || !out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    *out_count = 0;

    csilk_json_t* root = csilk_json_parse(body);
    if (!root) {
        return -1;
    }
    csilk_json_t* chart = csilk_json_get(root, "chart");
    csilk_json_t* result = chart ? csilk_json_get(chart, "result") : NULL;
    if (!result || !csilk_json_is_array(result) || csilk_json_array_size(result) == 0) {
        csilk_json_free(root);
        return -1;
    }

    csilk_json_t* item0 = csilk_json_array_get(result, 0);
    csilk_json_t* meta = csilk_json_get(item0, "meta");
    const char*   cur_s = meta ? csilk_json_get_string(meta, "currency") : NULL;
    const char*   currency = (cur_s && cur_s[0]) ? cur_s : "USD";
    int64_t       gmtoffset = meta ? db_get_int(meta, "gmtoffset") : 0;
    double        last_close = meta ? db_get_num(meta, "chartPreviousClose") : 0.0;
    if (last_close <= 0.0 && meta) {
        last_close = db_get_num(meta, "previousClose");
    }

    csilk_json_t* timestamps = csilk_json_get_array(item0, "timestamp");
    csilk_json_t* indicators = csilk_json_get(item0, "indicators");
    csilk_json_t* quotes = indicators ? csilk_json_get_array(indicators, "quote") : NULL;
    csilk_json_t* q0 = (quotes && csilk_json_is_array(quotes) && csilk_json_array_size(quotes) > 0)
                           ? csilk_json_array_get(quotes, 0)
                           : NULL;
    csilk_json_t* closes = q0 ? csilk_json_get_array(q0, "close") : NULL;

    if (!timestamps || !closes || !csilk_json_is_array(timestamps) ||
        !csilk_json_is_array(closes)) {
        csilk_json_free(root);
        return -1;
    }

    size_t tn = csilk_json_array_size(timestamps);
    size_t cn = csilk_json_array_size(closes);
    size_t n = tn < cn ? tn : cn;

    for (size_t i = 0; i < n; i++) {
        csilk_json_t* ts_node = csilk_json_array_get(timestamps, i);
        csilk_json_t* cl_node = csilk_json_array_get(closes, i);
        if (!ts_node || !cl_node || csilk_json_is_null(ts_node) || csilk_json_is_null(cl_node)) {
            continue;
        }
        double  close_val = csilk_json_as_double(cl_node, 0.0);
        int64_t ts_val = csilk_json_as_int64(ts_node, 0);
        if (close_val <= 0.0 || ts_val <= 0) {
            continue;
        }

        time_t    local_t = (time_t)(ts_val + gmtoffset);
        struct tm tm_loc;
        gmtime_r(&local_t, &tm_loc);
        char ymd[16];
        strftime(ymd, sizeof(ymd), "%Y-%m-%d", &tm_loc);

        if (mf_ymd_in_range(ymd, start_date, end_date)) {
            driver_history_append_bar(
                out_bars, max_bars, out_count, ymd, close_val, last_close, currency);
        }
        last_close = close_val;
    }

    csilk_json_free(root);
    return *out_count > 0 ? 0 : -1;
}

static time_t
ymd_to_epoch_utc(const char* ymd, int delta_days)
{
    if (!ymd || strlen(ymd) < 10) {
        return 0;
    }
    struct tm t = {0};
    t.tm_year = atoi(ymd) - 1900;
    t.tm_mon = atoi(ymd + 5) - 1;
    t.tm_mday = atoi(ymd + 8) + delta_days;
    t.tm_isdst = 0;
    return timegm(&t);
}

static int
yahoo_fetch_single(const char* symbol, market_quote_t* out_quote)
{
    if (!symbol || !symbol[0] || !out_quote) {
        return -1;
    }

    char norm[64];
    normalize_yahoo_symbol(symbol, norm, sizeof(norm));
    char encoded[192];
    driver_yahoo_encode_symbol(norm, encoded, sizeof(encoded));
    if (!encoded[0]) {
        return -1;
    }

    char url[512];
    snprintf(url,
             sizeof(url),
             "https://query1.finance.yahoo.com/v8/finance/chart/%s?interval=30m&range=1d",
             encoded);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 5, &len);
    if (!body || len == 0) {
        return -1;
    }

    int rc = driver_yahoo_parse_chart_json(body, symbol, out_quote);
    free(body);
    return rc;
}

static int
yahoo_fetch_history(const char*           symbol,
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

    char norm[64];
    normalize_yahoo_symbol(symbol, norm, sizeof(norm));
    char encoded[192];
    driver_yahoo_encode_symbol(norm, encoded, sizeof(encoded));
    if (!encoded[0]) {
        return -1;
    }

    time_t p1 = ymd_to_epoch_utc(start_date, -5);
    time_t p2 = ymd_to_epoch_utc(end_date, 2);
    char   url[512];
    if (p1 > 0 && p2 > p1) {
        snprintf(url,
                 sizeof(url),
                 "https://query1.finance.yahoo.com/v8/finance/chart/"
                 "%s?interval=1d&period1=%lld&period2=%lld",
                 encoded,
                 (long long)p1,
                 (long long)p2);
    } else {
        snprintf(url,
                 sizeof(url),
                 "https://query1.finance.yahoo.com/v8/finance/chart/%s?interval=1d&range=1y",
                 encoded);
    }

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 8, &len);
    if (!body || len == 0) {
        return -1;
    }
    int rc =
        driver_yahoo_parse_history_json(body, start_date, end_date, out_bars, max_bars, out_count);
    free(body);
    return rc;
}

static const char* const k_yahoo_aliases[] = {"Yahoo Finance", "forex", "commodity", "index", NULL};

static bool
yahoo_supports_search(const quote_search_hints_t* h)
{
    return h && !h->is_cn_code && !h->is_hk_code;
}

static quote_driver_t g_yahoo_driver = {
    .name = "yahoo",
    .source_type = "yahoo",
    .description = "Yahoo Finance (美股/外汇/全球指数)",
    .source_aliases = k_yahoo_aliases,
    .search_async = true,
    .allow_fallback = true,
    .default_priority = 50,
    .history_priority = 10,
    .supports_search_hints = yahoo_supports_search,
    .search = yahoo_search,
    .fetch_single = yahoo_fetch_single,
    .fetch_batch = NULL,
    .fetch_history = yahoo_fetch_history,
};

quote_driver_t*
get_yahoo_driver(void)
{
    return &g_yahoo_driver;
}
