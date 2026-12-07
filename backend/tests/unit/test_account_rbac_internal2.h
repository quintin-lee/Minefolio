#pragma once

static void
test_csv_import_rbac_and_isolation(csilk_db_pool_t* pool)
{
    printf("--- Testing CSV Import Ledger Isolation, Anti-Enumeration & RBAC ---\n");
    int64_t owner_id = 0, member_id = 0;
    assert(mf_auth_repo_create(pool, "imp_owner", "hash1", &owner_id) == 0 && owner_id > 0);
    assert(mf_auth_repo_create(pool, "imp_member", "hash2", &member_id) == 0 && member_id > 0);

    char s_oid[32], s_mid[32];
    snprintf(s_oid, sizeof(s_oid), "%lld", (long long)owner_id);
    snprintf(s_mid, sizeof(s_mid), "%lld", (long long)member_id);

    csilk_json_t* l1 = csilk_db_query_param_json(
        pool, "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'ImpL1', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t lid1 = db_get_int(csilk_json_array_get(l1, 0), "id");
    csilk_json_free(l1);

    csilk_json_t* l2 = csilk_db_query_param_json(
        pool, "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'ImpL2', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t lid2 = db_get_int(csilk_json_array_get(l2, 0), "id");
    csilk_json_free(l2);

    char s_l1[32], s_l2[32];
    snprintf(s_l1, sizeof(s_l1), "%lld", (long long)lid1);
    snprintf(s_l2, sizeof(s_l2), "%lld", (long long)lid2);
    csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner'), (?, ?, 'editor'), (?, ?, 'owner');",
        (const char*[]){s_l1, s_oid, s_l1, s_mid, s_l2, s_oid, NULL});

    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES "
        "(?, ?, 'ImpCash', 'asset', 'cash'), (?, ?, 'ImpCash', 'asset', 'cash');",
        (const char*[]){s_oid, s_l1, s_oid, s_l2, NULL});
    csilk_json_t* c1 = csilk_db_query_param_json(
        pool, "SELECT id FROM categories WHERE user_id=? AND ledger_id=? AND name='ImpCash';",
        (const char*[]){s_oid, s_l1, NULL});
    int64_t cat1 = db_get_int(csilk_json_array_get(c1, 0), "id");
    csilk_json_free(c1);
    csilk_json_t* c2 = csilk_db_query_param_json(
        pool, "SELECT id FROM categories WHERE user_id=? AND ledger_id=? AND name='ImpCash';",
        (const char*[]){s_oid, s_l2, NULL});
    int64_t cat2 = db_get_int(csilk_json_array_get(c2, 0), "id");
    csilk_json_free(c2);

    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type) VALUES (?, ?, 'ImpFood', 'expense');",
        (const char*[]){s_oid, s_l1, NULL});

    account_usecase_result_t acres = {0};
    create_account_cmd_t ac_l1_op = {.user_id = owner_id, .ledger_id = lid1, .name = "L1Op", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_l1_vw = {.user_id = owner_id, .ledger_id = lid1, .name = "L1Vw", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_l1_no = {.user_id = owner_id, .ledger_id = lid1, .name = "L1No", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_l2_op = {.user_id = owner_id, .ledger_id = lid2, .name = "L2Op", .institution = "bank_card", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_l1_op, &acres) == 0); int64_t acct_op = acres.id;
    assert(account_usecase_create(pool, &ac_l1_vw, &acres) == 0); int64_t acct_vw = acres.id;
    assert(account_usecase_create(pool, &ac_l1_no, &acres) == 0); int64_t acct_no = acres.id;
    assert(account_usecase_create(pool, &ac_l2_op, &acres) == 0); int64_t acct_l2 = acres.id;

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t as_l1_op = {.user_id = owner_id, .ledger_id = lid1, .category_id = cat1, .account_id = acct_op, .name = "SharedWallet", .current_value_str = "1000.00", .currency = "CNY"};
    create_asset_cmd_t as_l2_dup = {.user_id = owner_id, .ledger_id = lid2, .category_id = cat2, .account_id = acct_l2, .name = "SameNameInL2", .current_value_str = "5000.00", .currency = "CNY"};
    create_asset_cmd_t as_l1_vw = {.user_id = owner_id, .ledger_id = lid1, .category_id = cat1, .account_id = acct_vw, .name = "ReadonlyWallet", .current_value_str = "2000.00", .currency = "CNY"};
    create_asset_cmd_t as_l1_no = {.user_id = owner_id, .ledger_id = lid1, .category_id = cat1, .account_id = acct_no, .name = "HiddenSecret", .current_value_str = "9999.00", .currency = "CNY"};
    assert(asset_usecase_create(pool, &as_l1_op, &ares) == 0); int64_t asset_op = ares.id;
    assert(asset_usecase_create(pool, &as_l2_dup, &ares) == 0); int64_t asset_l2 = ares.id;
    assert(asset_usecase_create(pool, &as_l1_vw, &ares) == 0); int64_t asset_vw = ares.id;
    assert(asset_usecase_create(pool, &as_l1_no, &ares) == 0);

    // Permissions on lid1 for member_id: operator on acct_op, viewer on acct_vw, none on acct_no
    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_op, member_id, "operator", 0, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_vw, member_id, "viewer", 0, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_no, member_id, "none", 0, 0, &acres) == 0);

    // Seed future snapshot at 2026-11-25 on asset_op to verify backdated CSV expense invalidates it
    ledger_position_state_t dummy_pos = {0};
    money_t zero_m = money_zero(CURRENCY_CNY);
    assert(ledger_snapshot_save(pool, owner_id, asset_op, "2026-11-25", &dummy_pos, zero_m, "2026-11-25", 1, "[]") == 0);

    char* out_json = NULL;
    char  err_buf[256] = {0};

    // 0. Oversized payload (> 10MB) rejected before parsing
    assert(import_transactions_csv_execute(pool, 0, owner_id, lid1, "h\n", MF_MAX_CSV_IMPORT_BYTES + 1, &out_json, err_buf, sizeof(err_buf)) < 0);
    assert(import_daily_expenses_csv_execute(pool, 0, owner_id, lid1, "h\n", MF_MAX_CSV_IMPORT_BYTES + 1, &out_json, err_buf, sizeof(err_buf)) < 0);

    // 1. Transactions CSV import by member into lid1:
    //   row1: SharedWallet valid -> OK
    //   row2: SameNameInL2 (belongs to lid2, even for owner!) -> fail ("找不到资产")
    //   row3: HiddenSecret (none) -> fail ("找不到资产", NOT "无权限")
    //   row4: ReadonlyWallet (viewer) -> fail ("账户无记账权限")
    //   row5: SharedWallet with unknown linked_asset_name -> fail ("找不到关联资产")
    const char* tx_csv =
        "date,asset_name,category_name,transaction_type,source_type,amount,price_per_unit,quantity,fee,currency,linked_asset_name,note\n"
        "2026-11-20,SharedWallet,ImpFood,income,income,100,0,0,0,CNY,,ok_row\n"
        "2026-11-20,SameNameInL2,ImpFood,income,income,50,0,0,0,CNY,,cross_ledger\n"
        "2026-11-20,HiddenSecret,ImpFood,income,income,50,0,0,0,CNY,,hidden_probe\n"
        "2026-11-20,ReadonlyWallet,ImpFood,income,income,50,0,0,0,CNY,,viewer_blocked\n"
        "2026-11-20,SharedWallet,ImpFood,income,income,50,0,0,0,CNY,NoSuchLinked,bad_link\n";
    out_json = NULL;
    assert(import_transactions_csv_execute(pool, 0, member_id, lid1, tx_csv, strlen(tx_csv), &out_json, err_buf, sizeof(err_buf)) == 0);
    assert(out_json != NULL);
    csilk_json_t* res_obj = csilk_json_parse(out_json);
    assert(res_obj != NULL);
    assert(db_get_int(res_obj, "imported") == 1);
    assert(db_get_int(res_obj, "errors") == 4);
    const char* details = csilk_json_get_string(res_obj, "errors_detail");
    assert(details != NULL);
    assert(strstr(details, "找不到资产 'SameNameInL2'") != NULL);
    assert(strstr(details, "找不到资产 'HiddenSecret'") != NULL);
    assert(strstr(details, "账户无记账权限") != NULL);
    assert(strstr(details, "找不到关联资产 'NoSuchLinked'") != NULL);
    csilk_json_free(res_obj);
    free(out_json);

    // Owner tries importing into lid1 referencing lid2's SameNameInL2 -> must ALSO fail (no cross-ledger hijack)
    const char* owner_cross_csv =
        "date,asset_name,category_name,transaction_type,source_type,amount,price_per_unit,quantity,fee,currency,linked_asset_name,note\n"
        "2026-11-20,SameNameInL2,ImpFood,income,income,50,0,0,0,CNY,,cross_ledger\n";
    out_json = NULL;
    assert(import_transactions_csv_execute(pool, 0, owner_id, lid1, owner_cross_csv, strlen(owner_cross_csv), &out_json, err_buf, sizeof(err_buf)) == 0);
    res_obj = csilk_json_parse(out_json);
    assert(db_get_int(res_obj, "imported") == 0 && db_get_int(res_obj, "errors") == 1);
    csilk_json_free(res_obj);
    free(out_json);

    // Verify lid2 asset balance stayed 5000.0 untouched
    char s_al2[32];
    snprintf(s_al2, sizeof(s_al2), "%lld", (long long)asset_l2);
    csilk_json_t* chk_l2 = csilk_db_query_param_json(
        pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){s_al2, NULL});
    assert(db_get_num(csilk_json_array_get(chk_l2, 0), "current_value") == 5000.0);
    csilk_json_free(chk_l2);

    // 2. Daily expenses CSV import: valid row invalidates backdated snapshot; viewer/none rejected
    const char* de_csv =
        "date,asset_name,category_name,expense_type,amount,currency,note\n"
        "2026-11-20,SharedWallet,ImpFood,expense,30,CNY,ok_exp\n"
        "2026-11-20,ReadonlyWallet,ImpFood,expense,40,CNY,vw_exp\n"
        "2026-11-20,HiddenSecret,ImpFood,expense,50,CNY,no_exp\n";
    out_json = NULL;
    assert(import_daily_expenses_csv_execute(pool, 0, member_id, lid1, de_csv, strlen(de_csv), &out_json, err_buf, sizeof(err_buf)) == 0);
    res_obj = csilk_json_parse(out_json);
    assert(db_get_int(res_obj, "imported") == 1);
    assert(db_get_int(res_obj, "errors") == 2);
    details = csilk_json_get_string(res_obj, "errors_detail");
    assert(strstr(details, "找不到资产 'HiddenSecret'") != NULL);
    assert(strstr(details, "账户无记账权限") != NULL);
    csilk_json_free(res_obj);
    free(out_json);

    // Snapshot on 2026-11-25 must have been invalidated by 2026-11-20 daily expense import
    csilk_json_t* snap = NULL;
    assert(ledger_snapshot_get_latest(pool, owner_id, asset_op, NULL, &snap) == 0 && snap == NULL);

    // ReadonlyWallet balance untouched (2000.0)
    char s_avw[32];
    snprintf(s_avw, sizeof(s_avw), "%lld", (long long)asset_vw);
    csilk_json_t* chk_vw = csilk_db_query_param_json(
        pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){s_avw, NULL});
    assert(db_get_num(csilk_json_array_get(chk_vw, 0), "current_value") == 2000.0);
    csilk_json_free(chk_vw);
    printf("  [OK] CSV import enforces ledger isolation, anti-enumeration, RBAC write guard & snapshot invalidation\n");
}

static void
test_portfolio_shared_ledger_rbac(csilk_db_pool_t* pool)
{
    printf("--- Testing Portfolio Repository Shared Ledger + RBAC Alignment ---\n");
    int64_t owner_id = 0, member_id = 0;
    assert(mf_auth_repo_create(pool, "port_owner", "hash1", &owner_id) == 0 && owner_id > 0);
    assert(mf_auth_repo_create(pool, "port_member", "hash2", &member_id) == 0 && member_id > 0);

    char s_oid[32], s_mid[32];
    snprintf(s_oid, sizeof(s_oid), "%lld", (long long)owner_id);
    snprintf(s_mid, sizeof(s_mid), "%lld", (long long)member_id);

    csilk_json_t* lrow = csilk_db_query_param_json(
        pool, "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'PortShared', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t ledger_id = db_get_int(csilk_json_array_get(lrow, 0), "id");
    csilk_json_free(lrow);

    char s_lid[32];
    snprintf(s_lid, sizeof(s_lid), "%lld", (long long)ledger_id);
    csilk_db_exec_param(
        pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner'), (?, ?, 'viewer');",
        (const char*[]){s_lid, s_oid, s_lid, s_mid, NULL});

    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES "
        "(?, ?, 'PortCash', 'asset', 'cash'), "
        "(?, ?, 'PortStock', 'asset', 'stock'), "
        "(?, ?, 'PortLoan', 'asset', 'loan');",
        (const char*[]){s_oid, s_lid, s_oid, s_lid, s_oid, s_lid, NULL});
    csilk_json_t* cr = csilk_db_query_param_json(
        pool, "SELECT id, asset_type FROM categories WHERE user_id=? AND ledger_id=?;",
        (const char*[]){s_oid, s_lid, NULL});
    int64_t cat_cash = 0, cat_stock = 0, cat_loan = 0;
    for (size_t i = 0; i < csilk_json_array_size(cr); i++) {
        csilk_json_t* r = csilk_json_array_get(cr, i);
        const char*   at = csilk_json_get_string(r, "asset_type");
        if (strcmp(at, "cash") == 0) cat_cash = db_get_int(r, "id");
        if (strcmp(at, "stock") == 0) cat_stock = db_get_int(r, "id");
        if (strcmp(at, "loan") == 0) cat_loan = db_get_int(r, "id");
    }
    csilk_json_free(cr);

    account_usecase_result_t acres = {0};
    create_account_cmd_t ac_open = {.user_id = owner_id, .ledger_id = ledger_id, .name = "PortOpen", .institution = "broker", .currency = "CNY"};
    create_account_cmd_t ac_mask = {.user_id = owner_id, .ledger_id = ledger_id, .name = "PortMask", .institution = "broker", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_open, &acres) == 0); int64_t acct_open = acres.id;
    assert(account_usecase_create(pool, &ac_mask, &acres) == 0); int64_t acct_mask = acres.id;

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t c_cash = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = cat_cash, .account_id = acct_open, .name = "OwnerCash", .current_value_str = "10000.00", .currency = "CNY"};
    create_asset_cmd_t c_stk = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = cat_stock, .account_id = acct_open, .name = "OwnerStock", .current_value_str = "0.00", .quantity_str = "0", .cost_basis_str = "0.00", .net_value_str = "10.0", .currency = "CNY"};
    create_asset_cmd_t c_loan = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = cat_loan, .account_id = acct_open, .name = "OwnerLoan", .current_value_str = "500.00", .currency = "CNY"};
    create_asset_cmd_t c_mstk = {.user_id = owner_id, .ledger_id = ledger_id, .category_id = cat_stock, .account_id = acct_mask, .name = "OwnerMaskStock", .current_value_str = "9000.00", .quantity_str = "90.0", .cost_basis_str = "8000.00", .net_value_str = "100.0", .currency = "CNY"};
    assert(asset_usecase_create(pool, &c_cash, &ares) == 0); int64_t asset_cash = ares.id;
    assert(asset_usecase_create(pool, &c_stk, &ares) == 0); int64_t asset_stk = ares.id;
    assert(asset_usecase_create(pool, &c_loan, &ares) == 0);
    assert(asset_usecase_create(pool, &c_mstk, &ares) == 0);

    tx_usecase_result_t txres = {0};
    create_tx_cmd_t buy_cmd = {
        .user_id = owner_id, .ledger_id = ledger_id, .asset_id = asset_stk, .linked_asset_id = asset_cash,
        .category_id = cat_stock, .type = "buy", .amount_str = "1000.00", .price_str = "10.0", .quantity_str = "100.0",
        .currency = "CNY", .date = "2026-11-22", .note = "owner_buy"
    };
    assert(tx_usecase_create(pool, &buy_cmd, &txres) == 0);

    // Restrict member on acct_mask (mask_balance=1); acct_open remains unmasked viewer
    assert(account_permission_usecase_set(pool, owner_id, ledger_id, acct_mask, member_id, "viewer", 1, 0, &acres) == 0);

    mf_holding_item_t* items = NULL; size_t hcount = 0;
    assert(mf_portfolio_repo_get_holdings(pool, member_id, ledger_id, &items, &hcount) == 0);
    assert(hcount == 1 && items[0].asset_id == asset_stk);
    mf_portfolio_repo_free_holdings(items, hcount);

    mf_portfolio_trade_event_t* evs = NULL; size_t ecount = 0;
    assert(mf_portfolio_repo_get_trade_events(pool, member_id, ledger_id, &evs, &ecount) == 0);
    assert(ecount == 1 && evs[0].asset_id == asset_stk);
    mf_portfolio_repo_free_trade_events(evs, ecount);

    csilk_json_t* cat_assets = portfolio_repo_get_category_assets(pool, member_id, ledger_id);
    assert(cat_assets && csilk_json_array_size(cat_assets) == 2); // OwnerCash + OwnerStock, OwnerMaskStock excluded
    csilk_json_free(cat_assets);

    csilk_json_t* liabs = portfolio_repo_get_liability_assets(pool, member_id, ledger_id);
    assert(liabs && csilk_json_array_size(liabs) == 1);
    csilk_json_free(liabs);

    csilk_json_t* rec = portfolio_repo_get_recent_transactions(pool, member_id, ledger_id, 10);
    assert(rec && csilk_json_array_size(rec) == 1);
    csilk_json_free(rec);

    csilk_json_t* trend_a = portfolio_repo_get_trend_assets(pool, member_id, ledger_id);
    assert(trend_a && csilk_json_array_size(trend_a) == 3);
    csilk_json_free(trend_a);

    csilk_json_t* trend_l = portfolio_repo_get_trend_balance_logs(pool, member_id, ledger_id, "2026-11-01");
    assert(trend_l && csilk_json_array_size(trend_l) >= 1);
    csilk_json_free(trend_l);

    csilk_json_t* perf_t = portfolio_repo_get_performance_transactions(pool, member_id, ledger_id);
    assert(perf_t && csilk_json_array_size(perf_t) == 1);
    csilk_json_free(perf_t);

    csilk_json_t* hraw = portfolio_repo_get_holdings_raw(pool, member_id, ledger_id);
    assert(hraw && csilk_json_array_size(hraw) == 1);
    csilk_json_free(hraw);
    printf("  [OK] All 9 portfolio repo queries support shared ledger members + RBAC exclusion\n");
}

static void
test_dca_shared_ledger_and_rbac(csilk_db_pool_t* pool)
{
    printf("--- Testing DCA Ledger Isolation, Shared Access & Account RBAC ---\n");
    int64_t owner_id = 0, editor_id = 0, viewer_id = 0;
    assert(mf_auth_repo_create(pool, "dca_owner", "h1", &owner_id) == 0);
    assert(mf_auth_repo_create(pool, "dca_editor", "h2", &editor_id) == 0);
    assert(mf_auth_repo_create(pool, "dca_viewer", "h3", &viewer_id) == 0);

    char s_oid[32], s_eid[32], s_vid[32];
    snprintf(s_oid, sizeof(s_oid), "%lld", (long long)owner_id);
    snprintf(s_eid, sizeof(s_eid), "%lld", (long long)editor_id);
    snprintf(s_vid, sizeof(s_vid), "%lld", (long long)viewer_id);

    csilk_json_t* lr1 = csilk_db_query_param_json(
        pool, "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'DcaL1', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t lid1 = db_get_int(csilk_json_array_get(lr1, 0), "id");
    csilk_json_free(lr1);
    csilk_json_t* lr2 = csilk_db_query_param_json(
        pool, "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'DcaL2', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t lid2 = db_get_int(csilk_json_array_get(lr2, 0), "id");
    csilk_json_free(lr2);

    char s_l1[32], s_l2[32];
    snprintf(s_l1, sizeof(s_l1), "%lld", (long long)lid1);
    snprintf(s_l2, sizeof(s_l2), "%lld", (long long)lid2);
    csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner'), (?, ?, 'editor'), (?, ?, 'viewer'), (?, ?, 'owner');",
        (const char*[]){s_l1, s_oid, s_l1, s_eid, s_l1, s_vid, s_l2, s_oid, NULL});

    csilk_db_exec_param(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES "
        "(?, ?, 'DcaCash1', 'asset', 'cash'), (?, ?, 'DcaFund1', 'asset', 'fund'), (?, ?, 'DcaCash2', 'asset', 'cash');",
        (const char*[]){s_oid, s_l1, s_oid, s_l1, s_oid, s_l2, NULL});
    csilk_json_t* cr = csilk_db_query_param_json(
        pool, "SELECT id, name FROM categories WHERE user_id=?;", (const char*[]){s_oid, NULL});
    int64_t c_cash1 = 0, c_fund1 = 0, c_cash2 = 0;
    for (size_t i = 0; i < csilk_json_array_size(cr); i++) {
        csilk_json_t* r = csilk_json_array_get(cr, i);
        const char*   nm = csilk_json_get_string(r, "name");
        if (strcmp(nm, "DcaCash1") == 0) c_cash1 = db_get_int(r, "id");
        if (strcmp(nm, "DcaFund1") == 0) c_fund1 = db_get_int(r, "id");
        if (strcmp(nm, "DcaCash2") == 0) c_cash2 = db_get_int(r, "id");
    }
    csilk_json_free(cr);

    account_usecase_result_t acres = {0};
    create_account_cmd_t ac_open = {.user_id = owner_id, .ledger_id = lid1, .name = "DcaOpen", .institution = "fund_platform", .currency = "CNY"};
    create_account_cmd_t ac_mask = {.user_id = owner_id, .ledger_id = lid1, .name = "DcaMask", .institution = "fund_platform", .currency = "CNY"};
    create_account_cmd_t ac_none = {.user_id = owner_id, .ledger_id = lid1, .name = "DcaNone", .institution = "fund_platform", .currency = "CNY"};
    create_account_cmd_t ac_l2   = {.user_id = owner_id, .ledger_id = lid2, .name = "DcaL2", .institution = "bank_card", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_open, &acres) == 0); int64_t acct_open = acres.id;
    assert(account_usecase_create(pool, &ac_mask, &acres) == 0); int64_t acct_mask = acres.id;
    assert(account_usecase_create(pool, &ac_none, &acres) == 0); int64_t acct_none = acres.id;
    assert(account_usecase_create(pool, &ac_l2, &acres) == 0);   int64_t acct_l2 = acres.id;

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t a_cash1 = {.user_id = owner_id, .ledger_id = lid1, .category_id = c_cash1, .account_id = acct_open, .name = "DcaCashA", .current_value_str = "5000.00", .currency = "CNY"};
    create_asset_cmd_t a_fund_op = {.user_id = owner_id, .ledger_id = lid1, .category_id = c_fund1, .account_id = acct_open, .name = "DcaFundOpen", .current_value_str = "1000.00", .quantity_str = "100.0", .cost_basis_str = "900.00", .net_value_str = "10.0", .currency = "CNY"};
    create_asset_cmd_t a_fund_mk = {.user_id = owner_id, .ledger_id = lid1, .category_id = c_fund1, .account_id = acct_mask, .name = "DcaFundMask", .current_value_str = "8000.00", .quantity_str = "800.0", .cost_basis_str = "7000.00", .net_value_str = "10.0", .currency = "CNY"};
    create_asset_cmd_t a_fund_no = {.user_id = owner_id, .ledger_id = lid1, .category_id = c_fund1, .account_id = acct_none, .name = "DcaFundNone", .current_value_str = "9000.00", .quantity_str = "900.0", .cost_basis_str = "8000.00", .net_value_str = "10.0", .currency = "CNY"};
    create_asset_cmd_t a_cash2 = {.user_id = owner_id, .ledger_id = lid2, .category_id = c_cash2, .account_id = acct_l2, .name = "DcaCashL2", .current_value_str = "5000.00", .currency = "CNY"};
    assert(asset_usecase_create(pool, &a_cash1, &ares) == 0);   int64_t cash1 = ares.id;
    assert(asset_usecase_create(pool, &a_fund_op, &ares) == 0); int64_t fund_op = ares.id;
    assert(asset_usecase_create(pool, &a_fund_mk, &ares) == 0); int64_t fund_mk = ares.id;
    assert(asset_usecase_create(pool, &a_fund_no, &ares) == 0); int64_t fund_no = ares.id;
    assert(asset_usecase_create(pool, &a_cash2, &ares) == 0);   int64_t cash2 = ares.id;

    // Cross-ledger asset pairing rejected with 1004
    dca_usecase_result_t dres = {0};
    create_dca_plan_cmd_t bad_cross = {.user_id = owner_id, .ledger_id = lid1, .target_asset_id = fund_op, .funding_asset_id = cash2, .name = "Cross", .amount_str = "100.00"};
    assert(dca_usecase_create_plan(pool, &bad_cross, &dres) < 0 && dres.code == 1004);

    // Ledger-level viewer blocked from creating DCA plan even on unmasked account
    create_dca_plan_cmd_t bad_viewer = {.user_id = viewer_id, .ledger_id = lid1, .target_asset_id = fund_op, .funding_asset_id = cash1, .name = "ViewerBlock", .amount_str = "100.00"};
    assert(dca_usecase_create_plan(pool, &bad_viewer, &dres) < 0 && dres.code == 1004);

    // Owner creates 3 plans in lid1
    create_dca_plan_cmd_t p_op = {.user_id = owner_id, .ledger_id = lid1, .target_asset_id = fund_op, .funding_asset_id = cash1, .name = "PlanOpen", .amount_str = "100.00"};
    create_dca_plan_cmd_t p_mk = {.user_id = owner_id, .ledger_id = lid1, .target_asset_id = fund_mk, .funding_asset_id = cash1, .name = "PlanMask", .amount_str = "200.00"};
    create_dca_plan_cmd_t p_no = {.user_id = owner_id, .ledger_id = lid1, .target_asset_id = fund_no, .funding_asset_id = cash1, .name = "PlanNone", .amount_str = "300.00"};
    int64_t pid_op = dca_usecase_create_plan(pool, &p_op, &dres); assert(pid_op > 0);
    int64_t pid_mk = dca_usecase_create_plan(pool, &p_mk, &dres); assert(pid_mk > 0);
    int64_t pid_no = dca_usecase_create_plan(pool, &p_no, &dres); assert(pid_no > 0);

    // Simulate legacy NULL ledger_id row on pid_op to prove fallback compatibility
    char s_pop[32];
    snprintf(s_pop, sizeof(s_pop), "%lld", (long long)pid_op);
    csilk_db_exec_param(pool, "UPDATE dca_plans SET ledger_id = NULL WHERE id = ?;", (const char*[]){s_pop, NULL});

    // Grant editor_id: viewer+mask on acct_mask, none on acct_none, viewer on acct_open
    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_open, editor_id, "viewer", 0, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_mask, editor_id, "viewer", 1, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_none, editor_id, "none", 0, 0, &acres) == 0);

    int64_t total = 0;
    csilk_json_t* list = dca_usecase_list_plans(pool, editor_id, lid1, 1, 20, NULL, &total);
    assert(list != NULL && total == 2 && csilk_json_array_size(list) == 2); // pid_no hidden
    for (size_t i = 0; i < csilk_json_array_size(list); i++) {
        csilk_json_t* it = csilk_json_array_get(list, i);
        assert(db_get_int(it, "id") != pid_no);
        if (db_get_int(it, "id") == pid_mk) {
            assert(csilk_json_get_bool(it, "is_balance_masked") == true);
            assert(db_get_num(it, "target_current_value") == 0.0);
            assert(db_get_num(it, "target_cost_basis") == 0.0);
        }
    }
    csilk_json_free(list);

    // Summary excludes both masked and none (only PlanOpen = 1000.0)
    csilk_json_t* sum = dca_usecase_plan_summary(pool, editor_id, lid1);
    assert(sum != NULL && db_get_num(sum, "total_current_value") == 1000.0);
    csilk_json_free(sum);

    // Create pending execution on pid_op, verify editor_id with viewer account perm is blocked 1004 on confirm & skip & delete
    int64_t ex_id = mf_dca_repo_execution_create(pool, pid_op, owner_id, "2026-11-22", 100.0);
    assert(ex_id > 0);
    confirm_dca_execution_cmd_t ccmd = {.user_id = editor_id, .ledger_id = lid1, .exec_id = ex_id, .actual_amount_str = "100.00", .executed_price_str = "10.0"};
    dca_confirm_result_t cres = {0};
    assert(dca_usecase_confirm_execution(pool, &ccmd, &cres) != 0 && cres.code == 1004);
    assert(dca_usecase_skip_execution(pool, editor_id, lid1, ex_id, &dres) != 0 && dres.code == 1004);
    assert(dca_usecase_delete_plan(pool, editor_id, lid1, pid_op, &dres) != 0 && dres.code == 1004);

    // In lid2 pid_op is invisible
    total = 0;
    list = dca_usecase_list_plans(pool, owner_id, lid2, 1, 20, NULL, &total);
    assert(list != NULL && total == 0);
    csilk_json_free(list);
    printf("  [OK] DCA enforces ledger isolation, NULL fallback, shared access, masking & WRITE_TX\n");
}

static void
test_cashflow_shared_ledger_and_rbac(csilk_db_pool_t* pool)
{
    printf("--- Testing Cashflow Ledger Isolation, Shared Access & Account RBAC ---\n");
    int64_t owner_id = 0, editor_id = 0;
    assert(mf_auth_repo_create(pool, "cf_owner", "h1", &owner_id) == 0);
    assert(mf_auth_repo_create(pool, "cf_editor", "h2", &editor_id) == 0);

    char s_oid[32], s_eid[32];
    snprintf(s_oid, sizeof(s_oid), "%lld", (long long)owner_id);
    snprintf(s_eid, sizeof(s_eid), "%lld", (long long)editor_id);

    csilk_json_t* lr1 = csilk_db_query_param_json(
        pool, "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'CfL1', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t lid1 = db_get_int(csilk_json_array_get(lr1, 0), "id");
    csilk_json_free(lr1);
    csilk_json_t* lr2 = csilk_db_query_param_json(
        pool, "INSERT INTO ledgers (owner_id, name, currency) VALUES (?, 'CfL2', 'CNY') RETURNING id;",
        (const char*[]){s_oid, NULL});
    int64_t lid2 = db_get_int(csilk_json_array_get(lr2, 0), "id");
    csilk_json_free(lr2);

    char s_l1[32], s_l2[32];
    snprintf(s_l1, sizeof(s_l1), "%lld", (long long)lid1);
    snprintf(s_l2, sizeof(s_l2), "%lld", (long long)lid2);
    csilk_db_exec_param(
        pool, "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner'), (?, ?, 'editor'), (?, ?, 'owner');",
        (const char*[]){s_l1, s_oid, s_l1, s_eid, s_l2, s_oid, NULL});

    csilk_db_exec_param(
        pool, "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES (?, ?, 'CfCash1', 'asset', 'cash'), (?, ?, 'CfCash2', 'asset', 'cash');",
        (const char*[]){s_oid, s_l1, s_oid, s_l2, NULL});
    csilk_json_t* cr = csilk_db_query_param_json(
        pool, "SELECT id, name FROM categories WHERE user_id=?;", (const char*[]){s_oid, NULL});
    int64_t c1 = 0, c2 = 0;
    for (size_t i = 0; i < csilk_json_array_size(cr); i++) {
        csilk_json_t* r = csilk_json_array_get(cr, i);
        if (strcmp(csilk_json_get_string(r, "name"), "CfCash1") == 0) c1 = db_get_int(r, "id");
        if (strcmp(csilk_json_get_string(r, "name"), "CfCash2") == 0) c2 = db_get_int(r, "id");
    }
    csilk_json_free(cr);

    account_usecase_result_t acres = {0};
    create_account_cmd_t ac_op = {.user_id = owner_id, .ledger_id = lid1, .name = "CfOpen", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_mk = {.user_id = owner_id, .ledger_id = lid1, .name = "CfMask", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_no = {.user_id = owner_id, .ledger_id = lid1, .name = "CfNone", .institution = "bank_card", .currency = "CNY"};
    create_account_cmd_t ac_l2 = {.user_id = owner_id, .ledger_id = lid2, .name = "CfL2", .institution = "bank_card", .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_op, &acres) == 0); int64_t acct_op = acres.id;
    assert(account_usecase_create(pool, &ac_mk, &acres) == 0); int64_t acct_mk = acres.id;
    assert(account_usecase_create(pool, &ac_no, &acres) == 0); int64_t acct_no = acres.id;
    assert(account_usecase_create(pool, &ac_l2, &acres) == 0); int64_t acct_l2 = acres.id;

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t as_src = {.user_id = owner_id, .ledger_id = lid1, .category_id = c1, .account_id = acct_op, .name = "CfSrc", .current_value_str = "10000.00", .currency = "CNY"};
    create_asset_cmd_t as_op  = {.user_id = owner_id, .ledger_id = lid1, .category_id = c1, .account_id = acct_op, .name = "CfTgtOpen", .current_value_str = "100.00", .currency = "CNY"};
    create_asset_cmd_t as_mk  = {.user_id = owner_id, .ledger_id = lid1, .category_id = c1, .account_id = acct_mk, .name = "CfTgtMask", .current_value_str = "200.00", .currency = "CNY"};
    create_asset_cmd_t as_no  = {.user_id = owner_id, .ledger_id = lid1, .category_id = c1, .account_id = acct_no, .name = "CfTgtNone", .current_value_str = "300.00", .currency = "CNY"};
    create_asset_cmd_t as_l2  = {.user_id = owner_id, .ledger_id = lid2, .category_id = c2, .account_id = acct_l2, .name = "CfL2", .current_value_str = "400.00", .currency = "CNY"};
    assert(asset_usecase_create(pool, &as_src, &ares) == 0); int64_t src_id = ares.id;
    assert(asset_usecase_create(pool, &as_op, &ares) == 0);  int64_t op_id = ares.id;
    assert(asset_usecase_create(pool, &as_mk, &ares) == 0);  int64_t mk_id = ares.id;
    assert(asset_usecase_create(pool, &as_no, &ares) == 0);  int64_t no_id = ares.id;
    assert(asset_usecase_create(pool, &as_l2, &ares) == 0);  int64_t l2_id = ares.id;

    cashflow_usecase_result_t cfres = {0};
    create_cashflow_cmd_t bad_cross = {.user_id = owner_id, .ledger_id = lid1, .source_asset_id = src_id, .target_asset_id = l2_id, .name = "Bad", .flow_type = "dividend", .frequency = "monthly", .start_date = "2026-11-01", .expected_amount_str = "50.00"};
    int64_t tmp_id = 0;
    assert(cashflow_usecase_create_schedule(pool, &bad_cross, &tmp_id, &cfres) != 0 && cfres.code == 1004);

    create_cashflow_cmd_t cf_op = {.user_id = owner_id, .ledger_id = lid1, .source_asset_id = src_id, .target_asset_id = op_id, .name = "OpenDiv", .flow_type = "dividend", .frequency = "monthly", .start_date = "2026-11-01", .expected_amount_str = "50.00"};
    create_cashflow_cmd_t cf_mk = {.user_id = owner_id, .ledger_id = lid1, .source_asset_id = src_id, .target_asset_id = mk_id, .name = "MaskDiv", .flow_type = "dividend", .frequency = "monthly", .start_date = "2026-11-01", .expected_amount_str = "60.00"};
    create_cashflow_cmd_t cf_no = {.user_id = owner_id, .ledger_id = lid1, .source_asset_id = src_id, .target_asset_id = no_id, .name = "NoneDiv", .flow_type = "dividend", .frequency = "monthly", .start_date = "2026-11-01", .expected_amount_str = "70.00"};
    int64_t sid_op = 0, sid_mk = 0, sid_no = 0;
    assert(cashflow_usecase_create_schedule(pool, &cf_op, &sid_op, &cfres) == 0);
    assert(cashflow_usecase_create_schedule(pool, &cf_mk, &sid_mk, &cfres) == 0);
    assert(cashflow_usecase_create_schedule(pool, &cf_no, &sid_no, &cfres) == 0);

    // Owner confirms income on open & masked accounts in 2026-11
    int64_t tx_id = 0;
    confirm_cashflow_cmd_t inc_op = {.user_id = owner_id, .ledger_id = lid1, .source_asset_id = src_id, .target_asset_id = op_id, .amount_str = "50.00", .date = "2026-11-15", .name = "OpenInc"};
    confirm_cashflow_cmd_t inc_mk = {.user_id = owner_id, .ledger_id = lid1, .source_asset_id = src_id, .target_asset_id = mk_id, .amount_str = "60.00", .date = "2026-11-15", .name = "MaskInc"};
    assert(cashflow_usecase_confirm_income(pool, &inc_op, &tx_id, &cfres) == 0);
    assert(cashflow_usecase_confirm_income(pool, &inc_mk, &tx_id, &cfres) == 0);

    // Legacy NULL ledger_id on sid_op still appears under lid1
    char s_sop[32];
    snprintf(s_sop, sizeof(s_sop), "%lld", (long long)sid_op);
    csilk_db_exec_param(pool, "UPDATE cashflow_schedules SET ledger_id = NULL WHERE id = ?;", (const char*[]){s_sop, NULL});

    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_op, editor_id, "viewer", 0, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_mk, editor_id, "viewer", 1, 0, &acres) == 0);
    assert(account_permission_usecase_set(pool, owner_id, lid1, acct_no, editor_id, "none", 0, 0, &acres) == 0);

    csilk_json_t* list = NULL;
    assert(cashflow_usecase_list_schedules(pool, editor_id, lid1, &list, &cfres) == 0);
    assert(list != NULL && csilk_json_array_size(list) == 2); // NoneDiv excluded
    assert(db_get_int(csilk_json_array_get(list, 0), "id") != sid_no);
    assert(db_get_int(csilk_json_array_get(list, 1), "id") != sid_no);
    csilk_json_free(list);

    // Calendar actual_total excludes masked account (50.0, NOT 110.0), projected_total excludes NoneDiv
    query_calendar_cmd_t cal_cmd = {.user_id = editor_id, .ledger_id = lid1, .year = 2026, .month = 11};
    csilk_json_t* cal = NULL;
    assert(cashflow_usecase_get_calendar(pool, &cal_cmd, &cal, &cfres) == 0 && cal != NULL);
    assert(db_get_num(cal, "actual_total") == 50.0);
    csilk_json_free(cal);

    // Ledger lid2 sees 0 schedules from lid1
    list = NULL;
    assert(cashflow_usecase_list_schedules(pool, owner_id, lid2, &list, &cfres) == 0);
    assert(list != NULL && csilk_json_array_size(list) == 0);
    csilk_json_free(list);

    // Editor with viewer permission on acct_op cannot delete sid_op (1004)
    assert(cashflow_usecase_delete_schedule(pool, editor_id, lid1, sid_op, &cfres) != 0 && cfres.code == 1004);
    assert(cashflow_usecase_delete_schedule(pool, editor_id, lid1, sid_mk, &cfres) != 0 && cfres.code == 1004);
    printf("  [OK] Cashflow enforces ledger isolation, NULL fallback, shared access, calendar unmasked & delete RBAC\n");
}
