#pragma once
#include "common/market_types.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>

typedef struct quote_driver_s quote_driver_t;

struct quote_driver_s {
    const char* name;
    const char* source_type;
    int (*search)(const char* keyword, market_search_item_t* out_items, int max_items);
    int (*fetch_single)(const char* symbol, market_quote_t* out_quote);
    int (*fetch_batch)(const char** symbols, int count, market_quote_t* out_quotes, int* out_count);
    int (*fetch_history)(const char*           symbol,
                         const char*           start_date,
                         const char*           end_date,
                         market_history_bar_t* out_bars,
                         int                   max_bars,
                         int*                  out_count);
};

quote_driver_t* get_eastmoney_driver(void);
quote_driver_t* get_tencent_driver(void);
quote_driver_t* get_crypto_driver(void);
quote_driver_t* get_yahoo_driver(void);
quote_driver_t* get_coingecko_driver(void);

void driver_tencent_normalize_symbol(const char* in, char* out, size_t out_cap);
int  driver_tencent_parse_line(const char* line, market_quote_t* out_quote);
int  driver_tencent_parse_search(const char* body, market_search_item_t* out_items, int max_items);
int  driver_eastmoney_parse_search(const char* body, market_search_item_t* out_items, int max_items);
void driver_crypto_normalize_pair(const char* symbol, char* out_pair, size_t out_cap);
void driver_yahoo_encode_symbol(const char* symbol, char* out_buf, size_t out_cap);
int  driver_yahoo_parse_chart_json(const char*     body,
                                   const char*     fallback_symbol,
                                   market_quote_t* out_quote);
int  driver_eastmoney_parse_pingzhongdata(const char*           body,
                                          const char*           start_date,
                                          const char*           end_date,
                                          market_history_bar_t* out_bars,
                                          int                   max_bars,
                                          int*                  out_count);
int  driver_eastmoney_parse_sge_kline(const char*           body,
                                      const char*           start_date,
                                      const char*           end_date,
                                      market_history_bar_t* out_bars,
                                      int                   max_bars,
                                      int*                  out_count);
int  driver_eastmoney_parse_sina_gold_kline(const char*           body,
                                            const char*           start_date,
                                            const char*           end_date,
                                            market_history_bar_t* out_bars,
                                            int                   max_bars,
                                            int*                  out_count);
int  driver_tencent_parse_kline_json(const char*           body,
                                     const char*           norm_sym,
                                     const char*           currency,
                                     const char*           start_date,
                                     const char*           end_date,
                                     market_history_bar_t* out_bars,
                                     int                   max_bars,
                                     int*                  out_count);
int  driver_yahoo_parse_history_json(const char*           body,
                                     const char*           start_date,
                                     const char*           end_date,
                                     market_history_bar_t* out_bars,
                                     int                   max_bars,
                                     int*                  out_count);

static inline void
driver_trim_symbol(const char* in, char* out, size_t out_cap)
{
    if (!out || out_cap == 0) {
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
    if (len >= out_cap) {
        len = out_cap - 1;
    }
    if (len > 0) {
        memcpy(out, in, len);
    }
    out[len] = '\0';
}

static inline void
driver_history_append_bar(market_history_bar_t* out_bars,
                          int                   max_bars,
                          int*                  io_count,
                          const char*           date,
                          double                close_price,
                          double                prev_close,
                          const char*           currency)
{
    if (!out_bars || max_bars <= 0 || !io_count || !date || strlen(date) < 10 || close_price <= 0.0) {
        return;
    }
    int cnt = *io_count;
    if (cnt > 0 && strncmp(out_bars[cnt - 1].date, date, 10) == 0) {
        out_bars[cnt - 1].close_price = close_price;
        if (prev_close > 0.0) {
            out_bars[cnt - 1].prev_close = prev_close;
        }
        return;
    }
    if (cnt >= max_bars) {
        if (max_bars > 1) {
            memmove(out_bars, out_bars + 1, (size_t)(max_bars - 1) * sizeof(market_history_bar_t));
        }
        cnt = max_bars - 1;
    }
    market_history_bar_t* b = &out_bars[cnt];
    memset(b, 0, sizeof(*b));
    snprintf(b->date, sizeof(b->date), "%.*s", 10, date);
    b->close_price = close_price;
    b->prev_close = prev_close > 0.0 ? prev_close : 0.0;
    snprintf(b->currency, sizeof(b->currency), "%s", (currency && currency[0]) ? currency : "CNY");
    *io_count = cnt + 1;
}
