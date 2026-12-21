#include "services/market/quote_driver.h"
#include "services/market/quote_engine.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>

static struct {
    const char* ticker;
    const char* coingecko_id;
    const char* display_name;
} g_cg_id_map[] = {
    {"BTCUSDT",   "bitcoin",       "Bitcoin (比特币)" },
    {"ETHUSDT",   "ethereum",      "Ethereum (以太坊)"},
    {"BNBUSDT",   "binancecoin",   "BNB (币安币)"     },
    {"SOLUSDT",   "solana",        "Solana"           },
    {"XRPUSDT",   "ripple",        "Ripple (瑞波币)"  },
    {"DOGEUSDT",  "dogecoin",      "Dogecoin (狗狗币)"},
    {"ADAUSDT",   "cardano",       "Cardano (艾达币)" },
    {"AVAXUSDT",  "avalanche-2",   "Avalanche"        },
    {"DOTUSDT",   "polkadot",      "Polkadot (波卡)"  },
    {"TRXUSDT",   "tron",          "TRON (波场)"      },
    {"LINKUSDT",  "chainlink",     "Chainlink"        },
    {"MATICUSDT", "matic-network", "Polygon"          },
    {"UNIUSDT",   "uniswap",       "Uniswap"          },
    {"ATOMUSDT",  "cosmos",        "Cosmos"           },
    {"LTCUSDT",   "litecoin",      "Litecoin (莱特币)"},
    {"BCHUSDT",   "bitcoin-cash",  "Bitcoin Cash"     },
    {"FILUSDT",   "filecoin",      "Filecoin"         },
    {"APTUSDT",   "aptos",         "Aptos"            },
    {"ARBUSDT",   "arbitrum",      "Arbitrum"         },
    {"OPUSDT",    "optimism",      "Optimism"         },
    {"NEARUSDT",  "near",          "NEAR Protocol"    },
    {"SUIUSDT",   "sui",           "Sui"              },
    {"PEPEUSDT",  "pepe",          "Pepe"             },
    {"SHIBUSDT",  "shiba-inu",     "Shiba Inu"        },
    {NULL,        NULL,            NULL               }
};

static const char*
cg_lookup_id(const char* ticker_symbol)
{
    if (!ticker_symbol || !ticker_symbol[0]) {
        return NULL;
    }
    char   upper[64];
    size_t j = 0;
    for (size_t i = 0; ticker_symbol[i] && j + 1 < sizeof(upper); i++) {
        unsigned char ch = (unsigned char)ticker_symbol[i];
        if (isalnum(ch)) {
            upper[j++] = (char)toupper(ch);
        }
    }
    upper[j] = '\0';

    for (int i = 0; g_cg_id_map[i].ticker != NULL; i++) {
        if (strcmp(g_cg_id_map[i].ticker, upper) == 0) {
            return g_cg_id_map[i].coingecko_id;
        }
    }

    for (int i = 0; g_cg_id_map[i].ticker != NULL; i++) {
        size_t tlen = strlen(g_cg_id_map[i].ticker);
        if (tlen > 4 && strncmp(g_cg_id_map[i].ticker, upper, tlen - 4) == 0) {
            return g_cg_id_map[i].coingecko_id;
        }
    }
    return NULL;
}

static const char*
cg_lookup_ticker(const char* coingecko_id)
{
    if (!coingecko_id || !coingecko_id[0]) {
        return NULL;
    }
    for (int i = 0; g_cg_id_map[i].ticker != NULL; i++) {
        if (strcmp(g_cg_id_map[i].coingecko_id, coingecko_id) == 0) {
            return g_cg_id_map[i].ticker;
        }
    }
    return NULL;
}

static int
coingecko_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    if (!keyword || !keyword[0] || !out_items || max_items <= 0) {
        return 0;
    }

    char url[256];
    snprintf(url, sizeof(url), "https://api.coingecko.com/api/v3/search?query=%s", keyword);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 3, &len);
    if (!body || len == 0) {
        return 0;
    }

    csilk_json_t* root = csilk_json_parse(body);
    free(body);
    if (!root) {
        return 0;
    }

    csilk_json_t* coins = csilk_json_get_array(root, "coins");
    if (!coins || !csilk_json_is_array(coins)) {
        csilk_json_free(root);
        return 0;
    }

    int    found = 0;
    size_t n = csilk_json_array_size(coins);
    for (size_t i = 0; i < n && found < max_items; i++) {
        csilk_json_t* item = csilk_json_array_get(coins, i);
        const char*   cg_id = csilk_json_get_string(item, "id");
        const char*   sym = csilk_json_get_string(item, "symbol");
        const char*   name = csilk_json_get_string(item, "name");
        int           rank = (int)db_get_num(item, "market_cap_rank");
        if (!cg_id || !sym) {
            continue;
        }

        market_search_item_t* res = &out_items[found];
        memset(res, 0, sizeof(*res));

        char ticker[64];
        snprintf(ticker, sizeof(ticker), "%sUSDT", sym);
        strncpy(res->symbol, ticker, sizeof(res->symbol) - 1);
        if (name && name[0]) {
            snprintf(res->name, sizeof(res->name), "%s (%s)", name, sym);
        } else {
            strncpy(res->name, sym, sizeof(res->name) - 1);
        }
        strncpy(res->source, "coingecko", sizeof(res->source) - 1);
        strncpy(res->currency, "USD", sizeof(res->currency) - 1);
        if (rank > 0) {
            snprintf(res->market_desc, sizeof(res->market_desc), "加密货币 #%d", rank);
        } else {
            snprintf(res->market_desc, sizeof(res->market_desc), "加密货币 (CoinGecko)");
        }
        found++;
    }

    csilk_json_free(root);
    return found;
}

static int
coingecko_fetch_single(const char* symbol, market_quote_t* out_quote)
{
    if (!symbol || !symbol[0] || !out_quote) {
        return -1;
    }

    const char* cg_id = cg_lookup_id(symbol);
    if (!cg_id) {
        return -1;
    }

    char url[256];
    snprintf(url,
             sizeof(url),
             "https://api.coingecko.com/api/v3/coins/%s?localization=false&tickers=false"
             "&market_data=true&community_data=false&developer_data=false",
             cg_id);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 8, &len);
    if (!body || len == 0) {
        return -1;
    }

    csilk_json_t* root = csilk_json_parse(body);
    free(body);
    if (!root) {
        return -1;
    }

    csilk_json_t* md = csilk_json_get(root, "market_data");
    if (!md) {
        csilk_json_free(root);
        return -1;
    }

    double price_usd = db_get_num(md, "current_price.usd");
    double price_cny = db_get_num(md, "current_price.cny");
    double high_usd = db_get_num(md, "high_24h.usd");
    double low_usd = db_get_num(md, "low_24h.usd");
    double open_usd = db_get_num(md, "ath.usd");
    double change_pct = db_get_num(md, "price_change_percentage_24h");
    double change_amt_24h = db_get_num(md, "price_change_24h");
    double prev_close_usd = price_usd - change_amt_24h;

    (void)open_usd;
    (void)price_cny;

    if (price_usd <= 0.0) {
        csilk_json_free(root);
        return -1;
    }

    const char* coin_name = csilk_json_get_string(root, "name");
    const char* coin_sym = csilk_json_get_string(root, "symbol");

    memset(out_quote, 0, sizeof(*out_quote));

    const char* ticker = cg_lookup_ticker(cg_id);
    if (ticker) {
        strncpy(out_quote->symbol, ticker, sizeof(out_quote->symbol) - 1);
    } else {
        snprintf(
            out_quote->symbol, sizeof(out_quote->symbol), "%sUSDT", coin_sym ? coin_sym : symbol);
    }

    if (coin_name && coin_sym) {
        snprintf(out_quote->name, sizeof(out_quote->name), "%s (%s)", coin_name, coin_sym);
    } else {
        strncpy(out_quote->name, symbol, sizeof(out_quote->name) - 1);
    }

    out_quote->current_price = price_usd;
    out_quote->high_price = high_usd > 0.0 ? high_usd : 0.0;
    out_quote->low_price = low_usd > 0.0 ? low_usd : 0.0;
    out_quote->prev_close = prev_close_usd > 0.0 ? prev_close_usd : price_usd;
    out_quote->change_percent = change_pct;
    out_quote->change_amount = change_amt_24h;
    strncpy(out_quote->source, "coingecko", sizeof(out_quote->source) - 1);
    strncpy(out_quote->currency, "USD", sizeof(out_quote->currency) - 1);

    const char* last_updated = csilk_json_get_string(md, "last_updated");
    if (last_updated && last_updated[0]) {
        strncpy(out_quote->quote_time, last_updated, sizeof(out_quote->quote_time) - 1);
        mf_extract_ymd(last_updated, out_quote->nav_date);
    } else {
        time_t    now_t = time(NULL);
        struct tm tm_now;
        localtime_r(&now_t, &tm_now);
        strftime(
            out_quote->quote_time, sizeof(out_quote->quote_time), "%Y-%m-%d %H:%M:%S", &tm_now);
        strftime(out_quote->nav_date, sizeof(out_quote->nav_date), "%Y-%m-%d", &tm_now);
    }
    out_quote->is_estimated = false;

    csilk_json_free(root);
    return 0;
}

static int
coingecko_fetch_batch(const char** symbols, int count, market_quote_t* out_quotes, int* out_count)
{
    if (!symbols || count <= 0 || !out_quotes || !out_count) {
        return -1;
    }
    *out_count = 0;

    char ids[512] = {0};
    int  id_count = 0;
    for (int i = 0; i < count && id_count < 50; i++) {
        const char* cg_id = cg_lookup_id(symbols[i]);
        if (!cg_id) {
            continue;
        }
        if (id_count > 0) {
            strncat(ids, ",", sizeof(ids) - strlen(ids) - 1);
        }
        strncat(ids, cg_id, sizeof(ids) - strlen(ids) - 1);
        id_count++;
    }
    if (id_count == 0) {
        return -1;
    }

    char url[768];
    snprintf(url,
             sizeof(url),
             "https://api.coingecko.com/api/v3/simple/price?ids=%s"
             "&vs_currencies=usd&include_24hr_change=true&include_24hr_vol=false"
             "&include_last_updated_at=true",
             ids);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 8, &len);
    if (!body || len == 0) {
        return -1;
    }

    csilk_json_t* root = csilk_json_parse(body);
    free(body);
    if (!root) {
        return -1;
    }

    int filled = 0;
    for (int i = 0; i < count && filled < count; i++) {
        const char* cg_id = cg_lookup_id(symbols[i]);
        if (!cg_id) {
            continue;
        }
        csilk_json_t* coin_data = csilk_json_get(root, cg_id);
        if (!coin_data) {
            continue;
        }

        double price = db_get_num(coin_data, "usd");
        if (price <= 0.0) {
            continue;
        }

        double change_pct = db_get_num(coin_data, "usd_24h_change");
        double prev_close = change_pct != 0.0 ? price / (1.0 + change_pct / 100.0) : price;

        market_quote_t* q = &out_quotes[filled];
        memset(q, 0, sizeof(*q));
        strncpy(q->symbol, symbols[i], sizeof(q->symbol) - 1);
        strncpy(q->name, symbols[i], sizeof(q->name) - 1);
        q->current_price = price;
        q->change_percent = change_pct;
        q->change_amount = price - prev_close;
        q->prev_close = prev_close;
        strncpy(q->source, "coingecko", sizeof(q->source) - 1);
        strncpy(q->currency, "USD", sizeof(q->currency) - 1);

        double updated_ts = db_get_num(coin_data, "last_updated_at");
        if (updated_ts > 1e8) {
            time_t    ts = (time_t)updated_ts;
            struct tm tm_val;
            localtime_r(&ts, &tm_val);
            strftime(q->quote_time, sizeof(q->quote_time), "%Y-%m-%d %H:%M:%S", &tm_val);
            strftime(q->nav_date, sizeof(q->nav_date), "%Y-%m-%d", &tm_val);
        }
        q->is_estimated = false;
        filled++;
    }

    csilk_json_free(root);
    *out_count = filled;
    return filled > 0 ? 0 : -1;
}

static int
coingecko_fetch_history(const char*           symbol,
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

    const char* cg_id = cg_lookup_id(symbol);
    if (!cg_id) {
        return -1;
    }

    int days = 90;
    if (start_date && end_date && strlen(start_date) >= 10 && strlen(end_date) >= 10) {
        int       sy = atoi(start_date), sm = atoi(start_date + 5), sd = atoi(start_date + 8);
        int       ey = atoi(end_date), em_m = atoi(end_date + 5), ed = atoi(end_date + 8);
        struct tm ts = {.tm_year = sy - 1900, .tm_mon = sm - 1, .tm_mday = sd};
        struct tm te = {.tm_year = ey - 1900, .tm_mon = em_m - 1, .tm_mday = ed};
        time_t    tts = mktime(&ts), tte = mktime(&te);
        if (tte > tts) {
            days = (int)((tte - tts) / 86400) + 1;
        }
    }

    char days_str[16];
    if (days > 365) {
        snprintf(days_str, sizeof(days_str), "max");
    } else if (days > 90) {
        snprintf(days_str, sizeof(days_str), "%d", days);
    } else {
        snprintf(days_str, sizeof(days_str), "90");
    }

    char url[256];
    snprintf(url,
             sizeof(url),
             "https://api.coingecko.com/api/v3/coins/%s/market_chart?"
             "vs_currency=usd&days=%s&interval=daily",
             cg_id,
             days_str);

    size_t len = 0;
    char*  body = quote_engine_http_get(url, NULL, 10, &len);
    if (!body || len == 0) {
        return -1;
    }

    csilk_json_t* root = csilk_json_parse(body);
    free(body);
    if (!root) {
        return -1;
    }

    csilk_json_t* prices = csilk_json_get_array(root, "prices");
    if (!prices || !csilk_json_is_array(prices)) {
        csilk_json_free(root);
        return -1;
    }

    double last_close = 0.0;
    size_t n = csilk_json_array_size(prices);
    for (size_t i = 0; i < n; i++) {
        csilk_json_t* point = csilk_json_array_get(prices, i);
        if (!point || !csilk_json_is_array(point)) {
            continue;
        }
        if (csilk_json_array_size(point) < 2) {
            continue;
        }

        csilk_json_t* ts_elem = csilk_json_array_get(point, 0);
        csilk_json_t* px_elem = csilk_json_array_get(point, 1);
        if (!ts_elem || !px_elem) {
            continue;
        }
        const char* ts_str = csilk_json_string_value(ts_elem);
        const char* px_str = csilk_json_string_value(px_elem);
        double      ms = ts_str ? atof(ts_str) : 0.0;
        double      price = px_str ? atof(px_str) : 0.0;
        if (ms <= 0.0 || price <= 0.0) {
            continue;
        }

        time_t    ts_val = (time_t)(ms / 1000.0);
        struct tm tm_val;
        gmtime_r(&ts_val, &tm_val);
        char ymd[16];
        strftime(ymd, sizeof(ymd), "%Y-%m-%d", &tm_val);

        if (mf_ymd_in_range(ymd, start_date, end_date)) {
            driver_history_append_bar(out_bars, max_bars, out_count, ymd, price, last_close, "USD");
        }
        last_close = price;
    }

    csilk_json_free(root);
    return *out_count > 0 ? 0 : -1;
}

static bool
coingecko_supports_search(const quote_search_hints_t* h)
{
    return h && !h->is_cn_code && !h->is_hk_code && !h->has_non_ascii;
}

static quote_driver_t g_coingecko_driver = {
    .name = "coingecko",
    .source_type = "coingecko",
    .description = "CoinGecko (全币种加密货币)",
    .source_aliases = NULL,
    .search_async = true,
    .allow_fallback = true,
    .default_priority = 40,
    .history_priority = 20,
    .supports_search_hints = coingecko_supports_search,
    .search = coingecko_search,
    .fetch_single = coingecko_fetch_single,
    .fetch_batch = coingecko_fetch_batch,
    .fetch_history = coingecko_fetch_history,
};

quote_driver_t*
get_coingecko_driver(void)
{
    return &g_coingecko_driver;
}
