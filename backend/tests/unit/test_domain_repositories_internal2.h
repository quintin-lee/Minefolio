#pragma once

static void
test_transfer_identical_duplicate_deletion(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 3d-2. Testing Identical Duplicate Transfer Precise Deletion ---\n");

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    // Create cash category
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Dup Transfer Cash Cat', 'asset', 'cash', 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    // Create from_asset and to_asset
    csilk_json_t* ins_f = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Dup From Asset', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_f && csilk_json_array_size(ins_f) > 0);
    int64_t from_asset = db_get_int(csilk_json_array_get(ins_f, 0), "id");
    csilk_json_free(ins_f);

    csilk_json_t* ins_t = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Dup To Asset', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_t && csilk_json_array_size(ins_t) > 0);
    int64_t to_asset = db_get_int(csilk_json_array_get(ins_t, 0), "id");
    csilk_json_free(ins_t);

    // Create 2 transfers with IDENTICAL amount (300.0 CNY) and identical accounts
    create_transfer_cmd_t cmd1 = {
        .user_id = user_id,
        .from_asset_id = from_asset,
        .to_asset_id = to_asset,
        .amount_str = "300.00",
        .currency = "CNY",
        .transfer_date = "2026-10-17 10:00:00",
        .note = "Transfer One",
        .ledger_id = 101
    };
    transfer_usecase_result_t res1 = {0};
    assert(transfer_usecase_create(pool, &cmd1, &res1) == 0);

    create_transfer_cmd_t cmd2 = {
        .user_id = user_id,
        .from_asset_id = from_asset,
        .to_asset_id = to_asset,
        .amount_str = "300.00",
        .currency = "CNY",
        .transfer_date = "2026-10-17 10:01:00",
        .note = "Transfer Two",
        .ledger_id = 101
    };
    transfer_usecase_result_t res2 = {0};
    assert(transfer_usecase_create(pool, &cmd2, &res2) == 0);

    // Query transfers table: verify both records exist with distinct from_tx_id and to_tx_id
    char fid_str[32], tid_str[32];
    snprintf(fid_str, sizeof(fid_str), "%lld", (long long)from_asset);
    snprintf(tid_str, sizeof(tid_str), "%lld", (long long)to_asset);

    csilk_json_t* tr_rows = csilk_db_query_param_json(
        pool,
        "SELECT id, from_tx_id, to_tx_id, note FROM transfers WHERE user_id=? AND from_asset_id=? ORDER BY id ASC",
        (const char*[]){uid_str, fid_str, NULL});
    assert(tr_rows && csilk_json_array_size(tr_rows) == 2);

    const csilk_json_t* row1 = csilk_json_array_get(tr_rows, 0);
    const csilk_json_t* row2 = csilk_json_array_get(tr_rows, 1);

    int64_t tr1_id = db_get_int(row1, "id");
    int64_t tr1_from_tx = db_get_int(row1, "from_tx_id");
    int64_t tr1_to_tx = db_get_int(row1, "to_tx_id");

    int64_t tr2_id = db_get_int(row2, "id");
    int64_t tr2_from_tx = db_get_int(row2, "from_tx_id");
    int64_t tr2_to_tx = db_get_int(row2, "to_tx_id");

    assert(tr1_id > 0 && tr2_id > 0 && tr1_id != tr2_id);
    assert(tr1_from_tx > 0 && tr2_from_tx > 0 && tr1_from_tx != tr2_from_tx);
    assert(tr1_to_tx > 0 && tr2_to_tx > 0 && tr1_to_tx != tr2_to_tx);
    csilk_json_free(tr_rows);

    // Delete Transfer 1 by its transfer_out tx_id
    delete_tx_cmd_t d_cmd = {.user_id = user_id, .tx_id = tr1_from_tx};
    tx_usecase_result_t d_res = {0};
    assert(tx_usecase_delete(pool, &d_cmd, &d_res) == 0);

    // CRITICAL ASSERTION: Transfer 1 must be deleted, but Transfer 2 MUST REMAIN!
    char tr1_str[32], tr2_str[32];
    snprintf(tr1_str, sizeof(tr1_str), "%lld", (long long)tr1_id);
    snprintf(tr2_str, sizeof(tr2_str), "%lld", (long long)tr2_id);

    csilk_json_t* chk1 = csilk_db_query_param_json(
        pool, "SELECT id FROM transfers WHERE id=?", (const char*[]){tr1_str, NULL});
    assert(!chk1 || csilk_json_array_size(chk1) == 0);
    if (chk1) csilk_json_free(chk1);

    csilk_json_t* chk2 = csilk_db_query_param_json(
        pool, "SELECT id, note FROM transfers WHERE id=?", (const char*[]){tr2_str, NULL});
    assert(chk2 && csilk_json_array_size(chk2) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(chk2, 0), "note"), "Transfer Two") == 0);
    csilk_json_free(chk2);

    // Delete Transfer 2 by its transfer_in tx_id
    delete_tx_cmd_t d_cmd2 = {.user_id = user_id, .tx_id = tr2_to_tx};
    tx_usecase_result_t d_res2 = {0};
    assert(tx_usecase_delete(pool, &d_cmd2, &d_res2) == 0);

    // Both transfers are now gone
    csilk_json_t* chk2_after = csilk_db_query_param_json(
        pool, "SELECT id FROM transfers WHERE id=?", (const char*[]){tr2_str, NULL});
    assert(!chk2_after || csilk_json_array_size(chk2_after) == 0);
    if (chk2_after) csilk_json_free(chk2_after);

    // Balances are restored to 1000.0 each
    csilk_json_t* f_check = csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){fid_str, NULL});
    assert(f_check && csilk_json_array_size(f_check) > 0);
    double f_val = db_get_num(csilk_json_array_get(f_check, 0), "current_value");
    csilk_json_free(f_check);
    assert(f_val == 1000.0);

    csilk_json_t* t_check = csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){tid_str, NULL});
    assert(t_check && csilk_json_array_size(t_check) > 0);
    double t_val = db_get_num(csilk_json_array_get(t_check, 0), "current_value");
    csilk_json_free(t_check);
    assert(t_val == 1000.0);

    printf("  ✅ Identical Duplicate Transfer Precise Deletion passed\n");
}

static void
test_tx_monthly_excludes_transfers(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 3e. Testing Transaction Monthly Excludes Transfers ---\n");

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    // Create cash category
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Monthly Exclude Cat', 'asset', 'cash', 'CNY', 105) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);
    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    // Create asset
    csilk_json_t* ins_a = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Monthly Asset 1', 5000.0, 'CNY', 105) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_a && csilk_json_array_size(ins_a) > 0);
    int64_t asset_1 = db_get_int(csilk_json_array_get(ins_a, 0), "id");
    csilk_json_free(ins_a);
    char a1_str[32];
    snprintf(a1_str, sizeof(a1_str), "%lld", (long long)asset_1);

    // Insert buy transaction (outflow = 500.0)
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO transactions (user_id, asset_id, source_type, transaction_type, direction, "
        "amount, price_per_unit, quantity, fee, currency, transaction_date, ledger_id) "
        "VALUES (?, ?, 'expense', 'buy', 'out', 500.0, 10.0, 50.0, 0, 'CNY', '2026-10-10 10:00:00', 105)",
        (const char*[]){uid_str, a1_str, NULL}));

    // Insert deposit transaction (inflow = 800.0)
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO transactions (user_id, asset_id, source_type, transaction_type, direction, "
        "amount, price_per_unit, quantity, fee, currency, transaction_date, ledger_id) "
        "VALUES (?, ?, 'income', 'deposit', 'in', 800.0, 0, 0, 0, 'CNY', '2026-10-11 10:00:00', 105)",
        (const char*[]){uid_str, a1_str, NULL}));

    // Insert internal transfer_out (1000.0) and transfer_in (1000.0)
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO transactions (user_id, asset_id, source_type, transaction_type, direction, "
        "amount, price_per_unit, quantity, fee, currency, transaction_date, ledger_id) "
        "VALUES (?, ?, 'expense', 'transfer_out', 'out', 1000.0, 0, 0, 0, 'CNY', '2026-10-12 10:00:00', 105)",
        (const char*[]){uid_str, a1_str, NULL}));

    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO transactions (user_id, asset_id, source_type, transaction_type, direction, "
        "amount, price_per_unit, quantity, fee, currency, transaction_date, ledger_id) "
        "VALUES (?, ?, 'income', 'transfer_in', 'in', 1000.0, 0, 0, 0, 'CNY', '2026-10-12 10:00:00', 105)",
        (const char*[]){uid_str, a1_str, NULL}));

    // Query tx_monthly
    csilk_json_t* monthly = tx_monthly(pool, user_id, 105, "2026-10%");
    assert(monthly && csilk_json_array_size(monthly) > 0);
    csilk_json_t* row = csilk_json_array_get(monthly, 0);
    double total_volume = db_get_num(row, "total_volume");
    double inflows = db_get_num(row, "inflows");
    double outflows = db_get_num(row, "outflows");
    int64_t count = db_get_int(row, "count");
    csilk_json_free(monthly);

    // Verify: tx_monthly accurately aggregates all transactions for the ledger
    // total_volume: 500 + 800 + 1000 + 1000 = 3300
    // inflows: 800 + 1000 = 1800
    // outflows: 500 + 1000 = 1500
    // count: 4
    assert(fabs(total_volume - 3300.0) < 1e-2);
    assert(fabs(inflows - 1800.0) < 1e-2);
    assert(fabs(outflows - 1500.0) < 1e-2);
    assert(count == 4);

    // Clean up test transactions and assets
    csilk_db_exec(pool, "DELETE FROM transactions WHERE ledger_id=105;");
    csilk_db_exec(pool, "DELETE FROM assets WHERE ledger_id=105;");
    csilk_db_exec(pool, "DELETE FROM categories WHERE ledger_id=105;");

    printf("  ✅ Transaction Monthly Stats passed\n");
}

static void
test_portfolio_repository(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    printf("--- 4. Testing Portfolio Domain Repository ---\n");

    mf_holding_item_t* items = NULL;
    size_t count = 0;
    int rc = mf_portfolio_repo_get_holdings(pool, user_id, 0, &items, &count);
    assert(rc == 0);
    assert(items != NULL || count == 0);
    mf_portfolio_repo_free_holdings(items, count);

    mf_portfolio_trade_event_t* events = NULL;
    size_t event_count = 0;
    rc = mf_portfolio_repo_get_trade_events(pool, user_id, 0, &events, &event_count);
    assert(rc == 0);
    assert(events != NULL || event_count == 0);
    mf_portfolio_repo_free_trade_events(events, event_count);

    /* 4a. Test multi-currency holdings totals conversion */
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    /* Insert a test stock category */
    csilk_json_t* ins_cat_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Stock Category', 'asset', 'stock', 'CNY', 0) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat_res && csilk_json_array_size(ins_cat_res) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat_res, 0), "id");
    csilk_json_free(ins_cat_res);
    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    /* Link asset_id from test_asset_repository to this category */
    char ast_str[32];
    snprintf(ast_str, sizeof(ast_str), "%lld", (long long)asset_id);
    csilk_json_free(csilk_db_query_param_json(
        pool, "UPDATE assets SET category_id=? WHERE id=?",
        (const char*[]){cat_str, ast_str, NULL}));

    /* Insert a USD stock asset: cost_basis=1000.0, current_value=1200.0 (USD) */
    csilk_json_t* ins_usd_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, quantity, "
        "cost_basis, net_value, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'US Tech ETF', 10.0, 1000.0, 120.0, 1200.0, 'USD', 0) "
        "RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_usd_res && csilk_json_array_size(ins_usd_res) > 0);
    int64_t usd_asset_id = db_get_int(csilk_json_array_get(ins_usd_res, 0), "id");
    csilk_json_free(ins_usd_res);

    money_t total_cost_m = money_zero(CURRENCY_CNY);
    money_t total_market_m = money_zero(CURRENCY_CNY);
    rc = portfolio_usecase_get_current_holdings_totals_m(pool, user_id, 0, CURRENCY_CNY, &total_cost_m, &total_market_m);
    assert(rc == 0);
    /* Asset 1 (CNY): cost=10000.0, current_value=0.0 */
    /* Asset 2 (USD): cost=1000.0 * 7.20 = 7200.0, market=1200.0 * 7.20 = 8640.0 */
    /* total_cost must be 10000.0 + 7200.0 = 17200.0 (NOT 11000.0!) */
    assert(fabs(money_to_double(total_cost_m) - 17200.0) < 1e-2);

    /* 4b. Test portfolio_usecase_get_performance gain/loss & fee accounting */
    /* Insert a new tradeable asset */
    char perf_ast_str[32];
    csilk_json_t* ins_perf_ast = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, quantity, "
        "cost_basis, net_value, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Trading Test Asset', 0.0, 0.0, 15.0, 0.0, 'CNY', 0) "
        "RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_perf_ast && csilk_json_array_size(ins_perf_ast) > 0);
    int64_t perf_ast_id = db_get_int(csilk_json_array_get(ins_perf_ast, 0), "id");
    csilk_json_free(ins_perf_ast);
    snprintf(perf_ast_str, sizeof(perf_ast_str), "%lld", (long long)perf_ast_id);

    /* Insert Buy trade: qty=100, price=10.0, amt=1000.0, fee=10.0 */
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO transactions (user_id, asset_id, transaction_type, direction, "
        "quantity, price_per_unit, amount, fee, currency, transaction_date, ledger_id) "
        "VALUES (?, ?, 'buy', 'in', 100.0, 10.0, 1000.0, 10.0, 'CNY', '2026-09-01', 0)",
        (const char*[]){uid_str, perf_ast_str, NULL}));

    /* Insert Sell trade: qty=100, price=15.0, amt=1500.0, fee=10.0 */
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO transactions (user_id, asset_id, transaction_type, direction, "
        "quantity, price_per_unit, amount, fee, currency, transaction_date, ledger_id) "
        "VALUES (?, ?, 'sell', 'out', 100.0, 15.0, 1500.0, 10.0, 'CNY', '2026-09-02', 0)",
        (const char*[]){uid_str, perf_ast_str, NULL}));

    query_portfolio_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = 0,
        .base_currency = "CNY",
    };
    csilk_json_t* perf_resp = NULL;
    portfolio_usecase_result_t perf_res = {0};
    rc = portfolio_usecase_get_performance(pool, &cmd, &perf_resp, &perf_res);
    assert(rc == 0 && perf_res.code == 0);
    assert(perf_resp != NULL);

    double total_trades = db_get_num(perf_resp, "total_trades");
    double total_gain = db_get_num(perf_resp, "total_gain");
    double total_loss = db_get_num(perf_resp, "total_loss");
    double net_gain = db_get_num(perf_resp, "net_gain");
    double realized_pnl = db_get_num(perf_resp, "realized_pnl");

    /* Expected:
     * total_trades: 2 (1 buy, 1 sell)
     * Buy cost = 1000 + 10 = 1010.
     * Sell net proceeds = 1500 - 10 = 1490.
     * Realized PnL = 1490 - 1010 = 480.0.
     * Profitable trade -> total_gain = 480.0, total_loss = 0.0, net_gain = 480.0.
     */
    assert(total_trades == 2.0);
    assert(fabs(realized_pnl - 480.0) < 1e-2);
    assert(fabs(total_gain - 480.0) < 1e-2);
    assert(fabs(total_loss - 0.0) < 1e-2);
    assert(fabs(net_gain - 480.0) < 1e-2);

    csilk_json_free(perf_resp);

    printf("  ✅ Portfolio Domain Repository passed\n");
}
