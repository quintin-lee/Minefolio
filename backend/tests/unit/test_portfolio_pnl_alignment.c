#include "domain/portfolio/rules.h"
#include "application/market/usecases.h"
#include "application/portfolio/usecases.h"
#include "application/asset/usecases.h"
#include "application/transaction/usecases.h"
#include "application/report/commands.h"
#include "services/market/quote_driver.h"
#include "services/report_asset_service.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "core/ledger/ledger_engine.h"
#include "common/ledger_utils.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void
test_market_sync_currency_alignment(void)
{
    const char* test_db = "/tmp/test_mf_portfolio_pnl_sync.db";
    unlink(test_db);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", test_db);
    snprintf(wal, sizeof(wal), "%s-wal", test_db);
    unlink(shm);
    unlink(wal);

    setenv("MINEFOLIO_MARKET_MOCK", "1", 1);
    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", test_db);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_portfolio_pnl_32b!!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);

    int64_t user_id = 0;
    assert(mf_auth_repo_create(pool, "pnl_sync_user", "hash_sync_123", &user_id) == 0 &&
           user_id > 0);

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    csilk_json_t* led_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency, is_default) "
        "VALUES (?, 'Sync Ledger', 'CNY', 1) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(led_res && csilk_json_array_size(led_res) == 1);
    int64_t ledger_id = db_get_int(csilk_json_array_get(led_res, 0), "id");
    csilk_json_free(led_res);

    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    csilk_json_t* cat_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'US Stocks', 'asset', 'stock', 'USD', ?) RETURNING id",
        (const char*[]){uid_str, lid_str, NULL});
    assert(cat_res && csilk_json_array_size(cat_res) == 1);
    int64_t cat_id = db_get_int(csilk_json_array_get(cat_res, 0), "id");
    csilk_json_free(cat_res);

    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    /* Asset in USD; mock quote returns 100.0 CNY -> at USD->CNY=5.0, price must convert to 20.0 USD */
    csilk_json_t* asset_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
        "quantity, net_value, current_value, cost_basis) "
        "VALUES (?, ?, ?, 'Apple Inc', 'USD', 'AAPL', 'stock_us', 2.0, 10.0, 20.0, 20.0) RETURNING id",
        (const char*[]){uid_str, lid_str, cat_str, NULL});
    assert(asset_res && csilk_json_array_size(asset_res) == 1);
    int64_t asset_id = db_get_int(csilk_json_array_get(asset_res, 0), "id");
    csilk_json_free(asset_res);

    assert(exchange_rate_set("USD", 5.0) == 0);

    time_t    now_t = time(NULL);
    struct tm tm_now;
    localtime_r(&now_t, &tm_now);
    char today_str[16];
    strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);

    /* Create a snapshot for today so we can verify market sync invalidates it */
    assert(ledger_snapshot_save(
               pool, user_id, asset_id, today_str, NULL, money_zero(CURRENCY_USD), today_str, 1, NULL) ==
           0);
    csilk_json_t* snap_before = NULL;
    assert(ledger_snapshot_get_latest(pool, user_id, asset_id, today_str, &snap_before) == 0 &&
           snap_before != NULL);
    csilk_json_free(snap_before);

    csilk_json_t*           sync_data = NULL;
    market_usecase_result_t mres = {0};
    int rc = market_usecase_sync_single(pool, user_id, asset_id, &sync_data, &mres);
    assert(rc == 0 && mres.code == 0 && sync_data != NULL);
    assert(fabs(db_get_num(sync_data, "net_value") - 20.0) < 1e-4);
    csilk_json_free(sync_data);

    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    csilk_json_t* check_rows = csilk_db_query_param_json(
        pool,
        "SELECT net_value, current_value, currency FROM assets WHERE id=?",
        (const char*[]){aid_str, NULL});
    assert(check_rows && csilk_json_array_size(check_rows) == 1);
    const csilk_json_t* ar = csilk_json_array_get(check_rows, 0);
    assert(fabs(db_get_num(ar, "net_value") - 20.0) < 1e-4);
    assert(fabs(db_get_num(ar, "current_value") - 40.0) < 1e-4);
    assert(strcmp(csilk_json_get_string(ar, "currency"), "USD") == 0);
    csilk_json_free(check_rows);

    csilk_json_t* hist = mf_market_repo_price_history_list(pool, user_id, asset_id, 10);
    assert(hist && csilk_json_array_size(hist) == 1);
    const csilk_json_t* hr = csilk_json_array_get(hist, 0);
    assert(fabs(db_get_num(hr, "price") - 20.0) < 1e-4);
    assert(strcmp(csilk_json_get_string(hr, "currency"), "USD") == 0);
    csilk_json_free(hist);

    csilk_json_t* snap_after = NULL;
    assert(ledger_snapshot_get_latest(pool, user_id, asset_id, today_str, &snap_after) == 0 &&
           snap_after == NULL);

    /* Bulk sync test with a second USD asset */
    csilk_json_t* asset2_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
        "quantity, net_value, current_value, cost_basis) "
        "VALUES (?, ?, ?, 'Microsoft', 'USD', 'MSFT', 'stock_us', 3.0, 5.0, 15.0, 15.0) RETURNING id",
        (const char*[]){uid_str, lid_str, cat_str, NULL});
    assert(asset2_res && csilk_json_array_size(asset2_res) == 1);
    int64_t asset2_id = db_get_int(csilk_json_array_get(asset2_res, 0), "id");
    csilk_json_free(asset2_res);

    int synced = 0, failed = 0;
    assert(market_usecase_do_sync_user(pool, user_id, &synced, &failed) == 0);
    assert(synced == 2 && failed == 0);

    char aid2_str[32];
    snprintf(aid2_str, sizeof(aid2_str), "%lld", (long long)asset2_id);
    csilk_json_t* check2 = csilk_db_query_param_json(
        pool,
        "SELECT net_value, current_value FROM assets WHERE id=?",
        (const char*[]){aid2_str, NULL});
    assert(check2 && csilk_json_array_size(check2) == 1);
    assert(fabs(db_get_num(csilk_json_array_get(check2, 0), "net_value") - 20.0) < 1e-4);
    assert(fabs(db_get_num(csilk_json_array_get(check2, 0), "current_value") - 60.0) < 1e-4);
    csilk_json_free(check2);

    assert(exchange_rate_set("USD", 7.20) == 0);
    csilk_db_pool_free(pool);
    unlink(test_db);
    unlink(shm);
    unlink(wal);
    printf("PASS: test_market_sync_currency_alignment\n");
}

int main(void) {
    ledger_register_balance_hooks();
    currency_t cny = currency_from_str("CNY");

    // Scenario: Buy 1000 @ 2.0 = 2000, fee 10; Sell 400 @ 3.0 = 1200, fee 8; Dividend 100
    mf_holding_item_t item = {0};
    item.asset_id = 200;
    item.currency = cny;
    quantity_from_double(600.0, 4, &item.quantity);
    price_from_double(2.5, 4, cny, &item.net_value);
    money_from_double(1200.0, cny, &item.cost_basis);

    mf_portfolio_trade_event_t events[3] = {0};
    // 1. Buy 1000 @ 2.0 = 2000, fee 10
    events[0].asset_id = 200;
    snprintf(events[0].type, sizeof(events[0].type), "buy");
    quantity_from_double(1000.0, 4, &events[0].quantity);
    price_from_double(2.0, 4, cny, &events[0].price);
    money_from_double(2000.0, cny, &events[0].amount);
    money_from_double(10.0, cny, &events[0].fee);

    // 2. Sell 400 @ 3.0 = 1200, fee 8
    events[1].asset_id = 200;
    snprintf(events[1].type, sizeof(events[1].type), "sell");
    quantity_from_double(400.0, 4, &events[1].quantity);
    price_from_double(3.0, 4, cny, &events[1].price);
    money_from_double(1200.0, cny, &events[1].amount);
    money_from_double(8.0, cny, &events[1].fee);

    // 3. Dividend 100
    events[2].asset_id = 200;
    snprintf(events[2].type, sizeof(events[2].type), "dividend");
    money_from_double(100.0, cny, &events[2].amount);

    int rc = mf_portfolio_rule_apply_trade_events(&item, 1, events, 3);
    assert(rc == 0);

    // Realized capital gain = (1200 - 8) - 2010 * 0.4 + 100 = 488.0
    double realized = money_to_double(item.realized_pnl);
    assert(fabs(realized - 488.0) < 1e-4);

    // Cost basis remaining for 600 shares = 1200.0
    double cost = money_to_double(item.cost_basis);
    assert(fabs(cost - 1200.0) < 1e-4);

    printf("PASS: test_portfolio_pnl_alignment\n");
    test_market_sync_currency_alignment();

    /* E2E test: NAV-based daily PnL, estimation -> confirmation upgrade, daily history & position overview */
    {
        const char* db2 = "/tmp/test_mf_holding_daily_pnl.db";
        unlink(db2);
        char shm2[256], wal2[256];
        snprintf(shm2, sizeof(shm2), "%s-shm", db2);
        snprintf(wal2, sizeof(wal2), "%s-wal", db2);
        unlink(shm2);
        unlink(wal2);

        config_secret_set_test_override("DB_DSN", db2);
        csilk_db_pool_t* pool = NULL;
        assert(db_init(&pool) == 0 && pool != NULL);
        assert(db_run_migrations(pool) == 0);

        int64_t uid = 0;
        assert(mf_auth_repo_create(pool, "daily_pnl_u", "hash_dp_123", &uid) == 0 && uid > 0);
        char ustr[32];
        snprintf(ustr, sizeof(ustr), "%lld", (long long)uid);

        csilk_json_t* lr = csilk_db_query_param_json(
            pool,
            "INSERT INTO ledgers (owner_id, name, currency, is_default) VALUES (?, 'DP', 'CNY', 1) RETURNING id",
            (const char*[]){ustr, NULL});
        int64_t lid = db_get_int(csilk_json_array_get(lr, 0), "id");
        csilk_json_free(lr);
        char lstr[32];
        snprintf(lstr, sizeof(lstr), "%lld", (long long)lid);

        csilk_json_t* cr = csilk_db_query_param_json(
            pool,
            "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
            "VALUES (?, 'Funds', 'asset', 'fund', 'CNY', ?) RETURNING id",
            (const char*[]){ustr, lstr, NULL});
        int64_t cid = db_get_int(csilk_json_array_get(cr, 0), "id");
        csilk_json_free(cr);
        char cstr[32];
        snprintf(cstr, sizeof(cstr), "%lld", (long long)cid);

        /* Fund holding: 1000 shares, old net_value = 1.00, symbol 110011 -> mock returns 100.0 */
        csilk_json_t* ar = csilk_db_query_param_json(
            pool,
            "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
            "quantity, net_value, current_value, cost_basis) "
            "VALUES (?, ?, ?, '测试基金', 'CNY', '110011', 'eastmoney', 10.0, 90.0, 900.0, 900.0) RETURNING id",
            (const char*[]){ustr, lstr, cstr, NULL});
        int64_t aid = db_get_int(csilk_json_array_get(ar, 0), "id");
        csilk_json_free(ar);

        time_t    now_t = time(NULL);
        struct tm tm_now;
        localtime_r(&now_t, &tm_now);
        char today_str[16];
        strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);

        /* 1. Sync with intraday estimated NAV (prev_close=80.0, curr=100.0, qty=10 -> +200.0, +25%) */
        setenv("MINEFOLIO_MARKET_MOCK_PREV_CLOSE", "80.0", 1);
        setenv("MINEFOLIO_MARKET_MOCK_NAV_DATE", today_str, 1);
        setenv("MINEFOLIO_MARKET_MOCK_ESTIMATED", "1", 1);

        csilk_json_t*           sdata = NULL;
        market_usecase_result_t mres = {0};
        assert(market_usecase_sync_single(pool, uid, aid, &sdata, &mres) == 0);
        assert(csilk_json_get_bool(sdata, "is_estimated") == true);
        csilk_json_free(sdata);

        /* 2. Upgrade to confirmed NAV (is_estimated=0) */
        setenv("MINEFOLIO_MARKET_MOCK_ESTIMATED", "0", 1);
        assert(market_usecase_sync_single(pool, uid, aid, &sdata, &mres) == 0);
        assert(csilk_json_get_bool(sdata, "is_estimated") == false);
        csilk_json_free(sdata);

        /* 3. Subsequent stale estimated sync must NOT downgrade confirmed row */
        setenv("MINEFOLIO_MARKET_MOCK_PREV_CLOSE", "50.0", 1);
        setenv("MINEFOLIO_MARKET_MOCK_ESTIMATED", "1", 1);
        assert(market_usecase_sync_single(pool, uid, aid, &sdata, &mres) == 0);
        csilk_json_free(sdata);

        /* 4. Check holdings report */
        query_portfolio_cmd_t pcmd = {.user_id = uid, .ledger_id = lid, .base_currency = "CNY"};
        csilk_json_t*         h_resp = NULL;
        portfolio_usecase_result_t pres = {0};
        assert(portfolio_usecase_get_holdings(pool, &pcmd, &h_resp, &pres) == 0);
        const csilk_json_t* sum = csilk_json_get(h_resp, "summary");
        assert(fabs(db_get_num(sum, "total_daily_pnl") - 200.0) < 1e-2);
        assert(fabs(db_get_num(sum, "daily_pnl_pct") - 25.0) < 1e-2);
        assert(db_get_int(sum, "updated_today_count") == 1);
        const csilk_json_t* h0 = csilk_json_array_get(csilk_json_get(h_resp, "holdings"), 0);
        assert(csilk_json_get_bool(h0, "is_estimated") == false);
        assert(fabs(db_get_num(h0, "daily_pnl") - 200.0) < 1e-2);
        csilk_json_free(h_resp);

        /* 5. Check position_overview matches holdings.summary.total_daily_pnl */
        report_query_t  rq = {.user_id = uid, .ledger_id = lid, .base_currency = "CNY"};
        report_result_t rres = {0};
        report_position_overview(pool, &rq, &rres);
        assert(rres.code == 0 && rres.data_payload != NULL);
        assert(fabs(db_get_num(rres.data_payload, "daily_pnl") - 200.0) < 1e-2);
        assert(fabs(db_get_num(rres.data_payload, "daily_pnl_pct") - 25.0) < 1e-2);
        csilk_json_free(rres.data_payload);

        /* 6. Check daily PnL history API */
        query_daily_pnl_cmd_t dcmd = {
            .user_id = uid, .ledger_id = lid, .asset_id = 0, .days = 30, .base_currency = "CNY"};
        csilk_json_t* d_resp = NULL;
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd, &d_resp, &pres) == 0);
        assert(fabs(db_get_num(d_resp, "period_pnl") - 200.0) < 1e-2);
        assert(db_get_int(d_resp, "win_days") == 1);
        assert(csilk_json_array_size(csilk_json_get(d_resp, "days")) == 1);
        csilk_json_free(d_resp);

        /* 7. Manual net_value update (100 -> 110 -> daily_pnl = (110 - 80) * 10 = +300) */
        update_asset_cmd_t ucmd = {
            .user_id = uid, .id = aid, .has_net_value = true, .net_value = 110.0};
        asset_usecase_result_t ares = {0};
        assert(asset_usecase_update(pool, &ucmd, &ares) == 0);
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd, &d_resp, &pres) == 0);
        assert(fabs(db_get_num(d_resp, "period_pnl") - 300.0) < 1e-2);
        csilk_json_free(d_resp);

        unsetenv("MINEFOLIO_MARKET_MOCK_PREV_CLOSE");
        unsetenv("MINEFOLIO_MARKET_MOCK_NAV_DATE");
        unsetenv("MINEFOLIO_MARKET_MOCK_ESTIMATED");
        csilk_db_pool_free(pool);
        unlink(db2);
        unlink(shm2);
        unlink(wal2);
        printf("PASS: test_holding_daily_pnl_e2e\n");
    }

    /* Unit tests: historical quote/NAV parsers across mutual fund, SGE gold, Tencent CN/HK/US, Yahoo */
    {
        struct tm tm1 = {.tm_year = 2026 - 1900, .tm_mon = 2, .tm_mday = 1, .tm_hour = 7};
        struct tm tm2 = {.tm_year = 2026 - 1900, .tm_mon = 2, .tm_mday = 2, .tm_hour = 7};
        struct tm tm3 = {.tm_year = 2026 - 1900, .tm_mon = 2, .tm_mday = 3, .tm_hour = 7};
        long long ts1 = (long long)timegm(&tm1) * 1000LL;
        long long ts2 = (long long)timegm(&tm2) * 1000LL;
        long long ts3 = (long long)timegm(&tm3) * 1000LL;

        char em_js[512];
        snprintf(em_js,
                 sizeof(em_js),
                 "var ishb=false;var Data_netWorthTrend = ["
                 "{\"x\":%lld,\"y\":1.2000,\"equityReturn\":0},"
                 "{\"x\":%lld,\"y\":1.2600,\"equityReturn\":5},"
                 "{\"x\":%lld,\"y\":1.2400,\"equityReturn\":-1.59}"
                 "];var Data_ACWorthTrend=[];",
                 ts1,
                 ts2,
                 ts3);
        market_history_bar_t em_bars[8];
        int                  em_cnt = 0;
        assert(driver_eastmoney_parse_pingzhongdata(
                   em_js, "2026-03-02", "2026-03-03", em_bars, 8, &em_cnt) == 0);
        assert(em_cnt == 2);
        assert(strcmp(em_bars[0].date, "2026-03-02") == 0);
        assert(fabs(em_bars[0].close_price - 1.26) < 1e-6);
        assert(fabs(em_bars[0].prev_close - 1.20) < 1e-6);
        assert(strcmp(em_bars[1].date, "2026-03-03") == 0);
        assert(fabs(em_bars[1].close_price - 1.24) < 1e-6);
        assert(strcmp(em_bars[1].currency, "CNY") == 0);

        const char* sge_json =
            "{\"rc\":0,\"data\":{\"code\":\"AU9999\",\"preKPrice\":675.00,"
            "\"klines\":[\"2026-03-02,676.00,680.50,682.00,674.00,1000\","
            "\"2026-03-03,680.50,678.00,681.00,676.00,900\"]}}";
        market_history_bar_t sge_bars[8];
        int                  sge_cnt = 0;
        assert(driver_eastmoney_parse_sge_kline(
                   sge_json, "2026-03-02", "2026-03-03", sge_bars, 8, &sge_cnt) == 0);
        assert(sge_cnt == 2);
        assert(fabs(sge_bars[0].prev_close - 675.0) < 1e-6);
        assert(fabs(sge_bars[0].close_price - 680.5) < 1e-6);
        assert(fabs(sge_bars[1].prev_close - 680.5) < 1e-6);
        assert(fabs(sge_bars[1].close_price - 678.0) < 1e-6);

        const char* tc_json =
            "{\"code\":0,\"data\":{\"sh518880\":{\"day\":["
            "[\"2026-03-02\",\"11.368\",\"11.417\",\"11.419\",\"11.214\",\"100\"],"
            "[\"2026-03-03\",\"11.418\",\"11.259\",\"11.418\",\"11.202\",\"100\"]]}}}";
        market_history_bar_t tc_bars[8];
        int                  tc_cnt = 0;
        assert(driver_tencent_parse_kline_json(
                   tc_json, "sh518880", "CNY", "2026-03-02", "2026-03-03", tc_bars, 8, &tc_cnt) ==
               0);
        assert(tc_cnt == 2);
        assert(fabs(tc_bars[0].close_price - 11.417) < 1e-6);
        assert(fabs(tc_bars[1].prev_close - 11.417) < 1e-6);
        assert(fabs(tc_bars[1].close_price - 11.259) < 1e-6);

        /* US market close at 16:00 EST (21:00 UTC) -> +8h would be next day without gmtoffset */
        struct tm us_tm = {.tm_year = 2026 - 1900, .tm_mon = 2, .tm_mday = 2, .tm_hour = 21};
        long long us_ts = (long long)timegm(&us_tm);
        char      yh_json[512];
        snprintf(yh_json,
                 sizeof(yh_json),
                 "{\"chart\":{\"result\":[{\"meta\":{\"currency\":\"USD\",\"gmtoffset\":-18000,"
                 "\"chartPreviousClose\":260.0},\"timestamp\":[%lld],"
                 "\"indicators\":{\"quote\":[{\"close\":[264.72]}]}}]}}",
                 us_ts);
        market_history_bar_t yh_bars[4];
        int                  yh_cnt = 0;
        assert(driver_yahoo_parse_history_json(
                   yh_json, "2026-03-02", "2026-03-02", yh_bars, 4, &yh_cnt) == 0);
        assert(yh_cnt == 1);
        assert(strcmp(yh_bars[0].date, "2026-03-02") == 0);
        assert(strcmp(yh_bars[0].currency, "USD") == 0);
        assert(fabs(yh_bars[0].prev_close - 260.0) < 1e-6);
        assert(fabs(yh_bars[0].close_price - 264.72) < 1e-6);

        /* Tencent symbol normalization (uppercase prefix, 5-digit HK, whitespace trim) */
        char norm_sym[64];
        driver_tencent_normalize_symbol("SH600519", norm_sym, sizeof(norm_sym));
        assert(strcmp(norm_sym, "sh600519") == 0);
        driver_tencent_normalize_symbol("HK00700", norm_sym, sizeof(norm_sym));
        assert(strcmp(norm_sym, "hk00700") == 0);
        driver_tencent_normalize_symbol("00700", norm_sym, sizeof(norm_sym));
        assert(strcmp(norm_sym, "hk00700") == 0);
        driver_tencent_normalize_symbol(" USAAPL ", norm_sym, sizeof(norm_sym));
        assert(strcmp(norm_sym, "usAAPL") == 0);

        /* Sina domestic gold AU0 JSONP kline parser */
        const char* sina_au_jsonp =
            "/* comment */var=(["
            "{\"d\":\"2026-11-26\",\"o\":\"760.0\",\"c\":\"770.0\"},"
            "{\"d\":\"2026-11-27\",\"o\":\"766.9\",\"c\":\"785.84\"},"
            "{\"d\":\"2026-11-30\",\"o\":\"788.0\",\"c\":\"785.70\"}"
            "]);";
        market_history_bar_t sina_bars[4];
        int                  sina_cnt = 0;
        assert(driver_eastmoney_parse_sina_gold_kline(
                   sina_au_jsonp, "2026-11-27", "2026-11-30", sina_bars, 4, &sina_cnt) == 0);
        assert(sina_cnt == 2);
        assert(strcmp(sina_bars[0].date, "2026-11-27") == 0);
        assert(fabs(sina_bars[0].prev_close - 770.0) < 1e-6);
        assert(fabs(sina_bars[0].close_price - 785.84) < 1e-6);
        assert(strcmp(sina_bars[1].date, "2026-11-30") == 0);
        assert(fabs(sina_bars[1].close_price - 785.70) < 1e-6);

        printf("PASS: test_historical_quote_parsers\n");
    }

    /* Unit test: pure domain historical daily PnL replay + clearance day + additive telescoping */
    {
        currency_t cur = CURRENCY_CNY;
        const char* p_dates[4] = {"2026-03-02", "2026-03-03", "2026-03-04", "2026-03-05"};
        double      p_vals[4] = {10.0, 10.5, 10.2, 10.4};
        mf_portfolio_price_point_t prices[4] = {0};
        for (int i = 0; i < 4; i++) {
            snprintf(prices[i].price_date, sizeof(prices[i].price_date), "%s", p_dates[i]);
            price_from_double(p_vals[i], 4, cur, &prices[i].price);
        }

        mf_portfolio_trade_event_t events[4] = {0};
        events[0].asset_id = 1;
        snprintf(events[0].type, sizeof(events[0].type), "buy");
        snprintf(events[0].tx_date, sizeof(events[0].tx_date), "2026-03-02");
        quantity_from_double(100.0, 4, &events[0].quantity);
        money_from_double(1000.0, cur, &events[0].amount);
        price_from_double(10.0, 4, cur, &events[0].price);
        money_from_double(2.0, cur, &events[0].fee);

        events[1].asset_id = 1;
        snprintf(events[1].type, sizeof(events[1].type), "buy");
        snprintf(events[1].tx_date, sizeof(events[1].tx_date), "2026-03-04");
        quantity_from_double(50.0, 4, &events[1].quantity);
        money_from_double(510.0, cur, &events[1].amount);
        price_from_double(10.2, 4, cur, &events[1].price);
        money_from_double(1.0, cur, &events[1].fee);

        events[2].asset_id = 1;
        snprintf(events[2].type, sizeof(events[2].type), "dividend");
        snprintf(events[2].tx_date, sizeof(events[2].tx_date), "2026-03-05");
        money_from_double(15.0, cur, &events[2].amount);

        /* Clearance on 2026-03-06 with NO price bar that day */
        events[3].asset_id = 1;
        snprintf(events[3].type, sizeof(events[3].type), "sell");
        snprintf(events[3].tx_date, sizeof(events[3].tx_date), "2026-03-05");
        quantity_from_double(50.0, 4, &events[3].quantity);
        money_from_double(520.0, cur, &events[3].amount);
        price_from_double(10.4, 4, cur, &events[3].price);
        money_from_double(1.0, cur, &events[3].fee);

        /* Add a full clearance event on 2026-03-06 separately via an expanded 5-event array */
        mf_portfolio_trade_event_t events5[5] = {0};
        memcpy(events5, events, sizeof(events));
        events5[4].asset_id = 1;
        snprintf(events5[4].type, sizeof(events5[4].type), "sell");
        snprintf(events5[4].tx_date, sizeof(events5[4].tx_date), "2026-03-06");
        quantity_from_double(100.0, 4, &events5[4].quantity);
        money_from_double(1060.0, cur, &events5[4].amount);
        price_from_double(10.6, 4, cur, &events5[4].price);
        money_from_double(2.0, cur, &events5[4].fee);

        mf_portfolio_daily_pnl_row_t* rows = NULL;
        size_t                        row_cnt = 0;
        assert(mf_portfolio_rule_replay_daily_pnl(1,
                                                  cur,
                                                  quantity_zero(),
                                                  events5,
                                                  5,
                                                  prices,
                                                  4,
                                                  NULL,
                                                  NULL,
                                                  &rows,
                                                  &row_cnt) == 0);
        assert(row_cnt == 5);
        double sum_pnl = 0.0;
        for (size_t i = 0; i < row_cnt; i++) {
            sum_pnl += money_to_double(rows[i].daily_pnl);
        }
        assert(fabs(money_to_double(rows[0].daily_pnl) - (-2.0)) < 1e-2);
        assert(fabs(money_to_double(rows[1].daily_pnl) - 50.0) < 1e-2);
        assert(fabs(money_to_double(rows[2].daily_pnl) - (-31.0)) < 1e-2);
        assert(fabs(money_to_double(rows[3].daily_pnl) - 44.0) < 1e-2);
        assert(fabs(money_to_double(rows[4].daily_pnl) - 18.0) < 1e-2);
        /* Telescoping check: SUM(daily_pnl) == sell(519+1058) + div(15) - buy(1002+511) = 79.0 */
        assert(fabs(sum_pnl - 79.0) < 1e-2);
        free(rows);

        printf("PASS: test_historical_daily_pnl_replay_identity\n");
    }

    /* E2E test: historical backfill + tx_usecase_update / tx_usecase_delete cascade rebuild */
    {
        const char* db3 = "/tmp/test_mf_hist_backfill_e2e.db";
        unlink(db3);
        char shm3[256], wal3[256];
        snprintf(shm3, sizeof(shm3), "%s-shm", db3);
        snprintf(wal3, sizeof(wal3), "%s-wal", db3);
        unlink(shm3);
        unlink(wal3);

        config_secret_set_test_override("DB_DSN", db3);
        csilk_db_pool_t* pool = NULL;
        assert(db_init(&pool) == 0 && pool != NULL);
        assert(db_run_migrations(pool) == 0);

        int64_t uid = 0;
        assert(mf_auth_repo_create(pool, "hist_bf_u", "hash_bf_123", &uid) == 0 && uid > 0);
        char ustr[32];
        snprintf(ustr, sizeof(ustr), "%lld", (long long)uid);

        csilk_json_t* lr = csilk_db_query_param_json(
            pool,
            "INSERT INTO ledgers (owner_id, name, currency, is_default) VALUES (?, 'BF', 'CNY', 1) RETURNING id",
            (const char*[]){ustr, NULL});
        int64_t lid = db_get_int(csilk_json_array_get(lr, 0), "id");
        csilk_json_free(lr);
        char lstr[32];
        snprintf(lstr, sizeof(lstr), "%lld", (long long)lid);

        csilk_json_t* cr = csilk_db_query_param_json(
            pool,
            "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
            "VALUES (?, 'Funds', 'asset', 'fund', 'CNY', ?) RETURNING id",
            (const char*[]){ustr, lstr, NULL});
        int64_t cid = db_get_int(csilk_json_array_get(cr, 0), "id");
        csilk_json_free(cr);
        char cstr[32];
        snprintf(cstr, sizeof(cstr), "%lld", (long long)cid);

        csilk_json_t* ar = csilk_db_query_param_json(
            pool,
            "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
            "quantity, net_value, current_value, cost_basis) "
            "VALUES (?, ?, ?, '历史回测基金', 'CNY', '110011', 'fund_cn', 0.0, 10.0, 0.0, 0.0) RETURNING id",
            (const char*[]){ustr, lstr, cstr, NULL});
        int64_t aid = db_get_int(csilk_json_array_get(ar, 0), "id");
        csilk_json_free(ar);

        create_tx_cmd_t buy_cmd = {.user_id = uid,
                                   .ledger_id = lid,
                                   .asset_id = aid,
                                   .type = "buy",
                                   .amount_str = "1000.00",
                                   .price_str = "10.0",
                                   .quantity_str = "100.0",
                                   .fee_str = "5.00",
                                   .currency = "CNY",
                                   .date = "2026-03-02"};
        tx_usecase_result_t tres = {0};
        assert(tx_usecase_create(pool, &buy_cmd, &tres) == 0 && tres.created_id > 0);

        create_tx_cmd_t sell_cmd = {.user_id = uid,
                                    .ledger_id = lid,
                                    .asset_id = aid,
                                    .type = "sell",
                                    .amount_str = "420.00",
                                    .price_str = "10.5",
                                    .quantity_str = "40.0",
                                    .fee_str = "2.00",
                                    .currency = "CNY",
                                    .date = "2026-03-04"};
        assert(tx_usecase_create(pool, &sell_cmd, &tres) == 0 && tres.created_id > 0);
        int64_t sell_tx_id = tres.created_id;

        setenv("MINEFOLIO_MARKET_MOCK_HISTORY",
               "2026-03-01:9.90,2026-03-02:10.00,2026-03-03:10.50,2026-03-04:10.20,2026-03-05:10.80",
               1);
        setenv("MINEFOLIO_MARKET_MOCK_CURRENCY", "CNY", 1);

        csilk_json_t*           bf_res = NULL;
        market_usecase_result_t mres = {0};
        assert(market_usecase_backfill_asset_history(
                   pool, uid, aid, "2026-03-02", "2026-03-05", 0, false, &bf_res, &mres) == 0);
        assert(db_get_int(bf_res, "bars_fetched") >= 4);
        assert(db_get_int(bf_res, "days_rebuilt") == 4);
        csilk_json_free(bf_res);

        /* Verify asset.net_value updated from stale 10.0 to latest backfilled bar 10.80 */
        csilk_json_t* fresh_asset = asset_get_raw(pool, uid, aid);
        assert(fresh_asset && csilk_json_array_size(fresh_asset) == 1);
        assert(fabs(db_get_num(csilk_json_array_get(fresh_asset, 0), "net_value") - 10.80) < 1e-4);
        csilk_json_free(fresh_asset);

        query_daily_pnl_cmd_t dcmd = {.user_id = uid,
                                      .ledger_id = lid,
                                      .asset_id = aid,
                                      .month = "2026-03",
                                      .base_currency = "CNY"};
        csilk_json_t*              d_resp = NULL;
        portfolio_usecase_result_t pres = {0};
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd, &d_resp, &pres) == 0);
        /* 03-02:-5, 03-03:+50, 03-04:-20, 03-05:+36 => +61.00 */
        assert(fabs(db_get_num(d_resp, "period_pnl") - 61.0) < 1e-2);
        assert(csilk_json_array_size(csilk_json_get(d_resp, "days")) == 4);
        csilk_json_free(d_resp);

        /* Edit sell fee from 2 -> 12 -> triggers auto-rebuild -> period_pnl = +51.00 */
        update_tx_cmd_t ucmd = {.user_id = uid, .tx_id = sell_tx_id, .fee_str = "12.00"};
        assert(tx_usecase_update(pool, &ucmd, &tres) == 0);
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd, &d_resp, &pres) == 0);
        assert(fabs(db_get_num(d_resp, "period_pnl") - 51.0) < 1e-2);
        csilk_json_free(d_resp);

        /* Delete sell tx -> 100 shares on 03-04 & 03-05 -> -5 +50 -30 +60 = +75.00 */
        delete_tx_cmd_t dtx_cmd = {.user_id = uid, .tx_id = sell_tx_id};
        assert(tx_usecase_delete(pool, &dtx_cmd, &tres) == 0);
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd, &d_resp, &pres) == 0);
        assert(fabs(db_get_num(d_resp, "period_pnl") - 75.0) < 1e-2);
        csilk_json_free(d_resp);

        /* Verify latest_pnl_date returned even when querying empty next month 2026-04 */
        query_daily_pnl_cmd_t empty_m = {.user_id = uid,
                                         .ledger_id = lid,
                                         .asset_id = aid,
                                         .month = "2026-04",
                                         .base_currency = "CNY"};
        assert(portfolio_usecase_get_daily_pnl_history(pool, &empty_m, &d_resp, &pres) == 0);
        assert(csilk_json_array_size(csilk_json_get(d_resp, "days")) == 0);
        const char* latest_d = csilk_json_get_string(d_resp, "latest_pnl_date");
        assert(latest_d && strcmp(latest_d, "2026-03-05") == 0);
        csilk_json_free(d_resp);

        unsetenv("MINEFOLIO_MARKET_MOCK_HISTORY");
        unsetenv("MINEFOLIO_MARKET_MOCK_CURRENCY");
        csilk_db_pool_free(pool);
        unlink(db3);
        unlink(shm3);
        unlink(wal3);
        printf("PASS: test_historical_backfill_and_tx_rebuild_e2e\n");
    }

    /* E2E regression suite: stale-NAV intraday trade, gap rebuild, cleared-before-sync, cross-currency dividend, Yahoo TZ */
    {
        const char* db4 = "/tmp/test_mf_daily_pnl_reg.db";
        unlink(db4);
        char shm4[256], wal4[256];
        snprintf(shm4, sizeof(shm4), "%s-shm", db4);
        snprintf(wal4, sizeof(wal4), "%s-wal", db4);
        unlink(shm4);
        unlink(wal4);

        config_secret_set_test_override("DB_DSN", db4);
        csilk_db_pool_t* pool = NULL;
        assert(db_init(&pool) == 0 && pool != NULL);
        assert(db_run_migrations(pool) == 0);

        int64_t uid = 0;
        assert(mf_auth_repo_create(pool, "reg_pnl_u", "hash_reg_123", &uid) == 0 && uid > 0);
        char ustr[32];
        snprintf(ustr, sizeof(ustr), "%lld", (long long)uid);

        csilk_json_t* lr = csilk_db_query_param_json(
            pool,
            "INSERT INTO ledgers (owner_id, name, currency, is_default) VALUES (?, 'REG', 'CNY', 1) RETURNING id",
            (const char*[]){ustr, NULL});
        int64_t lid = db_get_int(csilk_json_array_get(lr, 0), "id");
        csilk_json_free(lr);
        char lstr[32];
        snprintf(lstr, sizeof(lstr), "%lld", (long long)lid);

        csilk_json_t* cr = csilk_db_query_param_json(
            pool,
            "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
            "VALUES (?, 'Stocks', 'asset', 'stock', 'CNY', ?) RETURNING id",
            (const char*[]){ustr, lstr, NULL});
        int64_t cid = db_get_int(csilk_json_array_get(cr, 0), "id");
        csilk_json_free(cr);
        char cstr[32];
        snprintf(cstr, sizeof(cstr), "%lld", (long long)cid);

        time_t    now_t = time(NULL);
        struct tm tm_now, tm_yest;
        localtime_r(&now_t, &tm_now);
        char today_str[16], yest_str[16];
        strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);
        tm_yest = tm_now;
        tm_yest.tm_mday -= 1;
        mktime(&tm_yest);
        strftime(yest_str, sizeof(yest_str), "%Y-%m-%d", &tm_yest);

        /* 1. Intraday buy today BEFORE today's quote sync */
        csilk_json_t* ar1 = csilk_db_query_param_json(
            pool,
            "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
            "quantity, net_value, current_value, cost_basis) "
            "VALUES (?, ?, ?, 'StaleNavStock', 'CNY', 'sh600519', 'stock_cn', 100.0, 10.0, 1000.0, 950.0) RETURNING id",
            (const char*[]){ustr, lstr, cstr, NULL});
        int64_t aid1 = db_get_int(csilk_json_array_get(ar1, 0), "id");
        csilk_json_free(ar1);
        char a1str[32];
        snprintf(a1str, sizeof(a1str), "%lld", (long long)aid1);

        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, currency, is_estimated, price_source) "
                   "VALUES (?, ?, 10.0, 9.5, 'CNY', 0, 'quote')",
                   (const char*[]){a1str, yest_str, NULL}) == 0);

        create_tx_cmd_t buy1 = {.user_id = uid,
                                .ledger_id = lid,
                                .asset_id = aid1,
                                .type = "buy",
                                .amount_str = "540.00",
                                .price_str = "10.8",
                                .quantity_str = "50.0",
                                .fee_str = "0",
                                .currency = "CNY",
                                .date = today_str};
        tx_usecase_result_t tres = {0};
        assert(tx_usecase_create(pool, &buy1, &tres) == 0);

        query_portfolio_cmd_t pcmd = {.user_id = uid, .ledger_id = lid, .base_currency = "CNY"};
        csilk_json_t*         h_resp = NULL;
        portfolio_usecase_result_t pres = {0};
        assert(portfolio_usecase_get_holdings(pool, &pcmd, &h_resp, &pres) == 0);
        const csilk_json_t* h_arr = csilk_json_get(h_resp, "holdings");
        assert(csilk_json_array_size(h_arr) == 1);
        const csilk_json_t* h0 = csilk_json_array_get(h_arr, 0);
        assert(strcmp(csilk_json_get_string(h0, "nav_date"), yest_str) == 0);
        assert(fabs(db_get_num(h0, "quantity") - 150.0) < 1e-4);
        assert(fabs(db_get_num(h0, "net_value") - 10.8) < 1e-4);
        assert(fabs(db_get_num(h0, "daily_pnl") - 50.0) < 1e-2);
        csilk_json_free(h_resp);

        csilk_json_t* detail = NULL;
        assert(asset_usecase_get(pool, uid, uid, aid1, &detail) == 0 && detail != NULL);
        assert(fabs(db_get_num(detail, "daily_pnl") - 50.0) < 1e-2);
        assert(csilk_json_get(detail, "daily_pnl_pct") != NULL);
        assert(fabs(db_get_num(detail, "daily_pnl_pct") - (50.0 / 950.0 * 100.0)) < 0.05);
        csilk_json_free(detail);

        /* 2. Missing-day gap + transaction update rebuild preserves 1-day bar_prev PnL */
        csilk_json_t* ar2 = csilk_db_query_param_json(
            pool,
            "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
            "quantity, net_value, current_value, cost_basis) "
            "VALUES (?, ?, ?, 'GapStock', 'CNY', '110011', 'fund_cn', 0.0, 10.0, 0.0, 0.0) RETURNING id",
            (const char*[]){ustr, lstr, cstr, NULL});
        int64_t aid2 = db_get_int(csilk_json_array_get(ar2, 0), "id");
        csilk_json_free(ar2);
        char a2str[32];
        snprintf(a2str, sizeof(a2str), "%lld", (long long)aid2);

        create_tx_cmd_t buy2 = {.user_id = uid,
                                .ledger_id = lid,
                                .asset_id = aid2,
                                .type = "buy",
                                .amount_str = "1000.00",
                                .price_str = "10.0",
                                .quantity_str = "100.0",
                                .fee_str = "0",
                                .currency = "CNY",
                                .date = "2026-11-20"};
        assert(tx_usecase_create(pool, &buy2, &tres) == 0 && tres.created_id > 0);
        int64_t buy2_id = tres.created_id;

        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, currency, is_estimated, price_source) "
                   "VALUES (?, '2026-11-20', 10.0, 0.0, 'CNY', 0, 'initial')",
                   (const char*[]){a2str, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, currency, is_estimated, price_source) "
                   "VALUES (?, '2026-11-30', 12.0, 11.8, 'CNY', 0, 'quote')",
                   (const char*[]){a2str, NULL}) == 0);

        quantity_t q100;
        quantity_from_double(100.0, 4, &q100);
        price_t p_120, p_118;
        price_from_double(12.0, 4, CURRENCY_CNY, &p_120);
        price_from_double(11.8, 4, CURRENCY_CNY, &p_118);
        assert(portfolio_usecase_record_asset_daily_pnl(
                   pool, uid, lid, aid2, "2026-11-30", q100, p_118, p_120, CURRENCY_CNY, false) ==
               0);

        update_tx_cmd_t upd_buy2 = {.user_id = uid, .tx_id = buy2_id, .fee_str = "5.00"};
        assert(tx_usecase_update(pool, &upd_buy2, &tres) == 0);

        query_daily_pnl_cmd_t dcmd2 = {
            .user_id = uid, .ledger_id = lid, .asset_id = aid2, .month = "2026-11", .base_currency = "CNY"};
        csilk_json_t* d_resp2 = NULL;
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd2, &d_resp2, &pres) == 0);
        csilk_json_t* days2 = csilk_json_get(d_resp2, "days");
        bool          found_nov30 = false;
        for (size_t i = 0; i < csilk_json_array_size(days2); i++) {
            const csilk_json_t* d = csilk_json_array_get(days2, i);
            if (strcmp(csilk_json_get_string(d, "date"), "2026-11-30") == 0) {
                found_nov30 = true;
                assert(fabs(db_get_num(d, "daily_pnl") - 20.0) < 1e-2);
            }
        }
        assert(found_nov30);
        csilk_json_free(d_resp2);

        /* 3. Cleared position BEFORE today's quote sync still records cleared-day daily_pnl */
        csilk_json_t* ar3 = csilk_db_query_param_json(
            pool,
            "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
            "quantity, net_value, current_value, cost_basis) "
            "VALUES (?, ?, ?, 'ClearedBeforeSync', 'CNY', '110011', 'eastmoney', 100.0, 10.0, 1000.0, 1000.0) RETURNING id",
            (const char*[]){ustr, lstr, cstr, NULL});
        int64_t aid3 = db_get_int(csilk_json_array_get(ar3, 0), "id");
        csilk_json_free(ar3);

        create_tx_cmd_t sell3 = {.user_id = uid,
                                 .ledger_id = lid,
                                 .asset_id = aid3,
                                 .type = "sell",
                                 .amount_str = "1050.00",
                                 .price_str = "10.5",
                                 .quantity_str = "100.0",
                                 .fee_str = "0",
                                 .currency = "CNY",
                                 .date = today_str};
        assert(tx_usecase_create(pool, &sell3, &tres) == 0);

        setenv("MINEFOLIO_MARKET_MOCK", "1", 1);
        setenv("MINEFOLIO_MARKET_MOCK_PREV_CLOSE", "10.0", 1);
        setenv("MINEFOLIO_MARKET_MOCK_NAV_DATE", today_str, 1);
        setenv("MINEFOLIO_MARKET_MOCK_ESTIMATED", "0", 1);
        csilk_json_t*           sdata3 = NULL;
        market_usecase_result_t mres3 = {0};
        assert(market_usecase_sync_single(pool, uid, aid3, &sdata3, &mres3) == 0);
        csilk_json_free(sdata3);
        unsetenv("MINEFOLIO_MARKET_MOCK_PREV_CLOSE");
        unsetenv("MINEFOLIO_MARKET_MOCK_NAV_DATE");
        unsetenv("MINEFOLIO_MARKET_MOCK_ESTIMATED");

        query_daily_pnl_cmd_t dcmd3 = {
            .user_id = uid, .ledger_id = lid, .asset_id = aid3, .days = 30, .base_currency = "CNY"};
        csilk_json_t* d_resp3 = NULL;
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd3, &d_resp3, &pres) == 0);
        assert(csilk_json_array_size(csilk_json_get(d_resp3, "days")) == 1);
        assert(fabs(db_get_num(d_resp3, "period_pnl") - 50.0) < 1e-2);
        csilk_json_free(d_resp3);

        /* 4. Cross-currency dividend (CNY dividend on USD holding) */
        assert(exchange_rate_set("USD", 7.0) == 0);
        csilk_json_t* ar4 = csilk_db_query_param_json(
            pool,
            "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
            "quantity, net_value, current_value, cost_basis) "
            "VALUES (?, ?, ?, 'UsdDivStock', 'USD', 'AAPL', 'stock_us', 100.0, 11.0, 1100.0, 1000.0) RETURNING id",
            (const char*[]){ustr, lstr, cstr, NULL});
        int64_t aid4 = db_get_int(csilk_json_array_get(ar4, 0), "id");
        csilk_json_free(ar4);
        char a4str[32];
        snprintf(a4str, sizeof(a4str), "%lld", (long long)aid4);

        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, currency, is_estimated, price_source) "
                   "VALUES (?, ?, 11.0, 10.0, 'USD', 0, 'quote')",
                   (const char*[]){a4str, today_str, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO transactions (user_id, ledger_id, asset_id, transaction_type, amount, currency, transaction_date) "
                   "VALUES (?, ?, ?, 'dividend', 70.0, 'CNY', ?)",
                   (const char*[]){ustr, lstr, a4str, today_str, NULL}) == 0);

        csilk_json_t* h_resp4 = NULL;
        assert(portfolio_usecase_get_holdings(pool, &pcmd, &h_resp4, &pres) == 0);
        const csilk_json_t* h_arr4 = csilk_json_get(h_resp4, "holdings");
        bool                found_usd = false;
        for (size_t i = 0; i < csilk_json_array_size(h_arr4); i++) {
            const csilk_json_t* hi = csilk_json_array_get(h_arr4, i);
            if (db_get_int(hi, "asset_id") == aid4) {
                found_usd = true;
                assert(fabs(db_get_num(hi, "daily_pnl") - 110.0) < 1e-2);
            }
        }
        assert(found_usd);
        csilk_json_free(h_resp4);

        price_t p_110, p_100;
        price_from_double(11.0, 4, CURRENCY_USD, &p_110);
        price_from_double(10.0, 4, CURRENCY_USD, &p_100);
        assert(portfolio_usecase_record_asset_daily_pnl(
                   pool, uid, lid, aid4, today_str, q100, p_100, p_110, CURRENCY_USD, false) == 0);

        query_daily_pnl_cmd_t dcmd4 = {
            .user_id = uid, .ledger_id = lid, .asset_id = aid4, .days = 30, .base_currency = "USD"};
        csilk_json_t* d_resp4 = NULL;
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd4, &d_resp4, &pres) == 0);
        assert(fabs(db_get_num(d_resp4, "period_pnl") - 110.0) < 1e-2);
        csilk_json_free(d_resp4);

        assert(exchange_rate_set("USD", 7.20) == 0);

        /* 5. Yahoo realtime chart vs history gmtoffset alignment under TZ=Asia/Shanghai */
        const char* old_tz = getenv("TZ");
        char*       old_tz_copy = old_tz ? strdup(old_tz) : NULL;
        setenv("TZ", "Asia/Shanghai", 1);
        tzset();

        struct tm us_tm = {.tm_year = 2026 - 1900, .tm_mon = 10, .tm_mday = 30, .tm_hour = 21};
        long long us_ts = (long long)timegm(&us_tm);
        char      yh_chart_json[512];
        snprintf(yh_chart_json,
                 sizeof(yh_chart_json),
                 "{\"chart\":{\"result\":[{\"meta\":{\"symbol\":\"AAPL\",\"currency\":\"USD\","
                 "\"gmtoffset\":-18000,\"regularMarketPrice\":264.72,\"chartPreviousClose\":260.0,"
                 "\"regularMarketTime\":%lld},\"timestamp\":[%lld],"
                 "\"indicators\":{\"quote\":[{\"close\":[264.72]}]}}]}}",
                 us_ts,
                 us_ts);

        market_quote_t q_rt = {0};
        assert(driver_yahoo_parse_chart_json(yh_chart_json, "AAPL", &q_rt) == 0);
        market_history_bar_t yh_bars_rt[4];
        int                  yh_bcnt = 0;
        assert(driver_yahoo_parse_history_json(
                   yh_chart_json, "2026-11-29", "2026-12-02", yh_bars_rt, 4, &yh_bcnt) == 0);
        assert(yh_bcnt == 1);
        assert(strcmp(q_rt.nav_date, "2026-11-30") == 0);
        assert(strcmp(yh_bars_rt[0].date, "2026-11-30") == 0);

        if (old_tz_copy) {
            setenv("TZ", old_tz_copy, 1);
            free(old_tz_copy);
        } else {
            unsetenv("TZ");
        }
        tzset();

        /* 6. Opening position buy (is_opening=true) + cascade rebuild toggle via tx_usecase_update */
        csilk_json_t* ar6 = csilk_db_query_param_json(
            pool,
            "INSERT INTO assets (user_id, ledger_id, category_id, name, currency, symbol, quote_source, "
            "quantity, net_value, current_value, cost_basis) "
            "VALUES (?, ?, ?, 'OpeningStock', 'CNY', '110022', 'fund_cn', 0.0, 1500.0, 0.0, 0.0) RETURNING id",
            (const char*[]){ustr, lstr, cstr, NULL});
        int64_t aid6 = db_get_int(csilk_json_array_get(ar6, 0), "id");
        csilk_json_free(ar6);
        char a6str[32];
        snprintf(a6str, sizeof(a6str), "%lld", (long long)aid6);

        create_tx_cmd_t buy6 = {.user_id = uid,
                                .ledger_id = lid,
                                .asset_id = aid6,
                                .type = "buy",
                                .amount_str = "1000.00",
                                .price_str = "100.0",
                                .quantity_str = "10.0",
                                .fee_str = "5.00",
                                .currency = "CNY",
                                .date = "2026-11-20",
                                .is_opening = true};
        assert(tx_usecase_create(pool, &buy6, &tres) == 0 && tres.created_id > 0);
        int64_t buy6_id = tres.created_id;

        csilk_json_t* old6 = tx_get_old(pool, uid, buy6_id);
        assert(old6 && csilk_json_array_size(old6) == 1);
        assert(db_get_int(csilk_json_array_get(old6, 0), "is_opening") == 1);
        csilk_json_free(old6);

        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, currency, is_estimated, price_source) "
                   "VALUES (?, '2026-11-20', 1485.75, 1460.21, 'CNY', 0, 'quote')",
                   (const char*[]){a6str, NULL}) == 0);
        assert(csilk_db_exec_param(
                   pool,
                   "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, currency, is_estimated, price_source) "
                   "VALUES (?, '2026-11-21', 1500.0, 1485.75, 'CNY', 0, 'quote')",
                   (const char*[]){a6str, NULL}) == 0);
        assert(portfolio_usecase_rebuild_asset_daily_pnl(pool, uid, aid6, "2026-11-20", NULL) == 0);

        query_daily_pnl_cmd_t dcmd6 = {
            .user_id = uid, .ledger_id = lid, .asset_id = aid6, .month = "2026-11", .base_currency = "CNY"};
        csilk_json_t* d_resp6 = NULL;
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd6, &d_resp6, &pres) == 0);
        assert(db_get_int(d_resp6, "flat_days") == 0);
        assert(db_get_int(d_resp6, "win_days") == 1);
        const csilk_json_t* mg6 = csilk_json_get(d_resp6, "max_gain_day");
        assert(mg6 && strcmp(csilk_json_get_string(mg6, "date"), "2026-11-21") == 0);
        csilk_json_t* days6 = csilk_json_get(d_resp6, "days");
        assert(csilk_json_array_size(days6) == 2);
        const csilk_json_t* d6_0 = csilk_json_array_get(days6, 0);
        const csilk_json_t* d6_1 = csilk_json_array_get(days6, 1);
        assert(strcmp(csilk_json_get_string(d6_0, "date"), "2026-11-20") == 0);
        assert(csilk_json_get_bool(d6_0, "is_opening_day") == true);
        assert(fabs(db_get_num(d6_0, "daily_pnl") - 0.0) < 1e-2);
        assert(strcmp(csilk_json_get_string(d6_1, "date"), "2026-11-21") == 0);
        assert(csilk_json_get_bool(d6_1, "is_opening_day") == false);
        assert(fabs(db_get_num(d6_1, "daily_pnl") - 142.50) < 1e-2);
        csilk_json_free(d_resp6);

        /* Toggle is_opening -> false triggers cascade rebuild exposing 13852.50 on 2026-11-20 */
        update_tx_cmd_t upd6_off = {
            .user_id = uid, .tx_id = buy6_id, .has_is_opening = true, .is_opening = false};
        assert(tx_usecase_update(pool, &upd6_off, &tres) == 0);
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd6, &d_resp6, &pres) == 0);
        days6 = csilk_json_get(d_resp6, "days");
        d6_0 = csilk_json_array_get(days6, 0);
        assert(csilk_json_get_bool(d6_0, "is_opening_day") == true);
        assert(fabs(db_get_num(d6_0, "daily_pnl") - 13852.50) < 1e-2);
        csilk_json_free(d_resp6);

        /* Toggle is_opening -> true restores daily_pnl = 0 on 2026-11-20 */
        update_tx_cmd_t upd6_on = {
            .user_id = uid, .tx_id = buy6_id, .has_is_opening = true, .is_opening = true};
        assert(tx_usecase_update(pool, &upd6_on, &tres) == 0);
        assert(portfolio_usecase_get_daily_pnl_history(pool, &dcmd6, &d_resp6, &pres) == 0);
        days6 = csilk_json_get(d_resp6, "days");
        d6_0 = csilk_json_array_get(days6, 0);
        assert(csilk_json_get_bool(d6_0, "is_opening_day") == true);
        assert(fabs(db_get_num(d6_0, "daily_pnl") - 0.0) < 1e-2);
        csilk_json_free(d_resp6);

        csilk_db_pool_free(pool);
        unlink(db4);
        unlink(shm4);
        unlink(wal4);
        printf("PASS: test_daily_pnl_edge_regressions\n");
    }

    return 0;
}
