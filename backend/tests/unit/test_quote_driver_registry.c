#include "application/market/source_usecases.h"
#include "services/market/quote_driver.h"
#include "services/market/quote_engine.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int g_stub_search_calls = 0;
static int g_stub_quote_calls = 0;
static int g_stub_history_calls = 0;

static int
stub_search(const char* keyword, market_search_item_t* out_items, int max_items)
{
    g_stub_search_calls++;
    if (!keyword || strcmp(keyword, "CUSTOM_ONLY_KEY") != 0 || max_items <= 0) {
        return 0;
    }
    memset(&out_items[0], 0, sizeof(out_items[0]));
    snprintf(out_items[0].symbol, sizeof(out_items[0].symbol), "CUST1");
    snprintf(out_items[0].name, sizeof(out_items[0].name), "Custom Stub Asset");
    snprintf(out_items[0].source, sizeof(out_items[0].source), "custom_src");
    snprintf(out_items[0].currency, sizeof(out_items[0].currency), "USD");
    out_items[0].current_price = 123.45;
    return 1;
}

static int
stub_fetch_single(const char* symbol, market_quote_t* out_quote)
{
    g_stub_quote_calls++;
    memset(out_quote, 0, sizeof(*out_quote));
    snprintf(out_quote->symbol, sizeof(out_quote->symbol), "%s", symbol);
    snprintf(out_quote->source, sizeof(out_quote->source), "custom_src");
    snprintf(out_quote->currency, sizeof(out_quote->currency), "USD");
    out_quote->current_price = 88.88;
    out_quote->change_percent = 1.25;
    return 0;
}

static int
stub_fetch_history(const char*           symbol,
                   const char*           start_date,
                   const char*           end_date,
                   market_history_bar_t* out_bars,
                   int                   max_bars,
                   int*                  out_count)
{
    (void)symbol;
    (void)start_date;
    (void)end_date;
    g_stub_history_calls++;
    if (!out_bars || max_bars <= 0 || !out_count) {
        return -1;
    }
    memset(&out_bars[0], 0, sizeof(out_bars[0]));
    snprintf(out_bars[0].date, sizeof(out_bars[0].date), "2026-12-01");
    snprintf(out_bars[0].currency, sizeof(out_bars[0].currency), "USD");
    out_bars[0].close_price = 99.99;
    *out_count = 1;
    return 0;
}

static bool
stub_supports_search(const quote_search_hints_t* hints)
{
    return hints && !hints->is_cn_code && !hints->is_hk_code;
}

static const char* const k_stub_aliases[] = {"custom_alias", NULL};

static quote_driver_t g_stub_driver = {
    .name = "custom_test",
    .source_type = "custom_src",
    .description = "Custom Stub Driver",
    .source_aliases = k_stub_aliases,
    .search_async = false,
    .allow_fallback = false,
    .default_priority = 1,
    .history_priority = 1,
    .supports_search_hints = stub_supports_search,
    .search = stub_search,
    .fetch_single = stub_fetch_single,
    .fetch_batch = NULL,
    .fetch_history = stub_fetch_history,
};

static quote_driver_t g_stub_driver_v2 = {
    .name = "custom_test",
    .source_type = "custom_src_v2",
    .description = "Custom Stub Driver V2",
    .source_aliases = k_stub_aliases,
    .search_async = false,
    .allow_fallback = false,
    .default_priority = 1,
    .history_priority = 1,
    .supports_search_hints = stub_supports_search,
    .search = stub_search,
    .fetch_single = stub_fetch_single,
    .fetch_batch = NULL,
    .fetch_history = stub_fetch_history,
};

int
main(void)
{
    printf("=== Running Unit Test: Quote Driver Registry ===\n");

    quote_driver_registry_reset();
    quote_driver_registry_init();

    /* 1. Built-in 5 drivers ordered by default_priority and exposed to usecase */
    quote_driver_t* list[QUOTE_DRIVER_MAX_REGISTERED];
    int             n = quote_driver_list(list, QUOTE_DRIVER_MAX_REGISTERED);
    assert(n == 5);
    assert(strcmp(list[0]->name, "eastmoney") == 0);
    assert(strcmp(list[1]->name, "tencent") == 0);
    assert(strcmp(list[2]->name, "crypto") == 0);
    assert(strcmp(list[3]->name, "coingecko") == 0);
    assert(strcmp(list[4]->name, "yahoo") == 0);

    mf_market_driver_info_t infos[16];
    int                     ni = market_source_usecase_list_drivers(infos, 16);
    assert(ni == 5);
    for (int i = 0; i < 5; i++) {
        assert(strcmp(infos[i].name, list[i]->name) == 0);
        assert(infos[i].source_type[0] != '\0');
        assert(infos[i].description[0] != '\0');
    }
    assert(market_source_usecase_list_drivers(NULL, 16) == 0);
    assert(market_source_usecase_list_drivers(infos, 0) == 0);

    /* 2. Lookup by name, source_type, and aliases (including legacy "Yahoo Finance") */
    assert(quote_driver_find(NULL) == NULL);
    assert(quote_driver_find("") == NULL);
    assert(quote_driver_find("nonexistent_driver") == NULL);
    assert(strcmp(quote_driver_find("binance")->name, "crypto") == 0);
    assert(strcmp(quote_driver_find("okx")->name, "crypto") == 0);
    assert(strcmp(quote_driver_find("stock_hk")->name, "tencent") == 0);
    assert(strcmp(quote_driver_find("stock_us")->name, "tencent") == 0);
    assert(strcmp(quote_driver_find("fund")->name, "eastmoney") == 0);
    assert(strcmp(quote_driver_find("gold_cn")->name, "eastmoney") == 0);
    assert(strcmp(quote_driver_find("forex")->name, "yahoo") == 0);
    assert(strcmp(quote_driver_find("commodity")->name, "yahoo") == 0);
    assert(strcmp(quote_driver_find("index")->name, "yahoo") == 0);
    assert(strcmp(quote_driver_find("Yahoo Finance")->name, "yahoo") == 0);

    /* 3. Quote routing (including SGE gold no-fallback fix) */
    quote_driver_t* order[QUOTE_DRIVER_MAX_REGISTERED];
    int             cnt = quote_driver_route_quote("AU9999", "gold_cn", order, 16);
    assert(cnt == 1);
    assert(strcmp(order[0]->name, "eastmoney") == 0);

    cnt = quote_driver_route_quote("AU9999", "yahoo", order, 16);
    assert(cnt == 1);
    assert(strcmp(order[0]->name, "eastmoney") == 0);

    cnt = quote_driver_route_quote("110011", NULL, order, 16);
    assert(cnt == 5);
    assert(strcmp(order[0]->name, "eastmoney") == 0);
    assert(strcmp(order[1]->name, "tencent") == 0);

    cnt = quote_driver_route_quote("600519", "stock_cn", order, 16);
    assert(cnt == 5);
    assert(strcmp(order[0]->name, "tencent") == 0);
    assert(strcmp(order[1]->name, "eastmoney") == 0);

    cnt = quote_driver_route_quote("BTCUSDT", "binance", order, 16);
    assert(cnt == 5);
    assert(strcmp(order[0]->name, "crypto") == 0);

    cnt = quote_driver_route_quote("USDCNY=X", "forex", order, 16);
    assert(cnt == 5);
    assert(strcmp(order[0]->name, "yahoo") == 0);

    cnt = quote_driver_route_quote("AAPL", "unknown_src", order, 16);
    assert(cnt == 5);
    assert(strcmp(order[0]->name, "eastmoney") == 0);

    cnt = quote_driver_route_quote("AAPL", NULL, order, 16);
    assert(cnt == 5);
    assert(strcmp(order[0]->name, "eastmoney") == 0);

    assert(quote_driver_route_quote("", NULL, order, 16) == 0);

    /* 4. History routing */
    cnt = quote_driver_route_history("AU9999", NULL, order, 16);
    assert(cnt == 4);
    assert(strcmp(order[0]->name, "eastmoney") == 0);

    cnt = quote_driver_route_history("BTC-USD", "coingecko", order, 16);
    assert(cnt == 4);
    assert(strcmp(order[0]->name, "coingecko") == 0);

    cnt = quote_driver_route_history("600519", NULL, order, 16);
    assert(cnt == 4);
    assert(strcmp(order[0]->name, "eastmoney") == 0);
    assert(strcmp(order[1]->name, "tencent") == 0);

    cnt = quote_driver_route_history("sh600519", NULL, order, 16);
    assert(cnt == 4);
    assert(strcmp(order[0]->name, "tencent") == 0);

    cnt = quote_driver_route_history("AAPL", NULL, order, 16);
    assert(cnt == 4);
    assert(strcmp(order[0]->name, "yahoo") == 0);
    assert(strcmp(order[1]->name, "coingecko") == 0);
    assert(strcmp(order[2]->name, "tencent") == 0);
    assert(strcmp(order[3]->name, "eastmoney") == 0);

    assert(quote_driver_route_history(NULL, NULL, order, 16) == 0);

    /* 5. Dynamic register, dispatch, override, unregister, reset */
    assert(quote_driver_register(NULL) == -1);
    assert(quote_driver_unregister("does_not_exist") == -1);
    assert(quote_driver_register(&g_stub_driver) == 0);

    n = quote_driver_list(list, QUOTE_DRIVER_MAX_REGISTERED);
    assert(n == 6);
    assert(strcmp(list[0]->name, "custom_test") == 0);

    ni = market_source_usecase_list_drivers(infos, 16);
    assert(ni == 6);
    assert(strcmp(infos[0].name, "custom_test") == 0);

    assert(strcmp(quote_driver_find("custom_alias")->name, "custom_test") == 0);

    g_stub_quote_calls = 0;
    market_quote_t q;
    assert(quote_engine_fetch_quote("TESTSYM", "custom_src", &q) == 0);
    assert(g_stub_quote_calls == 1);
    assert(strcmp(q.source, "custom_src") == 0);
    assert(q.current_price == 88.88);

    g_stub_history_calls = 0;
    market_history_bar_t bars[4];
    int                  bar_cnt = 0;
    assert(quote_engine_fetch_history("TESTSYM", "custom_src", NULL, NULL, bars, 4, &bar_cnt) == 0);
    assert(g_stub_history_calls == 1);
    assert(bar_cnt == 1);
    assert(bars[0].close_price == 99.99);

    quote_search_cache_clear();
    g_stub_search_calls = 0;
    market_search_item_t items[8];
    /* Disable built-in network calls during offline unit test by temporarily removing others */
    assert(quote_driver_unregister("tencent") == 0);
    assert(quote_driver_unregister("coingecko") == 0);
    assert(quote_driver_unregister("yahoo") == 0);
    assert(quote_driver_unregister("crypto") == 0);
    assert(quote_driver_unregister("eastmoney") == 0);
    int s_cnt = quote_engine_search("CUSTOM_ONLY_KEY", items, 8);
    assert(s_cnt == 1);
    assert(g_stub_search_calls == 1);
    assert(strcmp(items[0].symbol, "CUST1") == 0);
    quote_search_cache_clear();

    /* Override in place */
    assert(quote_driver_register(&g_stub_driver_v2) == 0);
    assert(quote_driver_list(list, QUOTE_DRIVER_MAX_REGISTERED) == 1);
    assert(strcmp(list[0]->source_type, "custom_src_v2") == 0);

    /* Unregister and reset */
    assert(quote_driver_unregister("custom_test") == 0);
    assert(quote_driver_list(list, QUOTE_DRIVER_MAX_REGISTERED) == 0);

    quote_driver_registry_reset();
    assert(quote_driver_list(list, QUOTE_DRIVER_MAX_REGISTERED) == 5);

    printf("✓ All quote driver registry tests passed!\n");
    return 0;
}
