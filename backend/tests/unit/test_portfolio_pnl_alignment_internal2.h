#pragma once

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
