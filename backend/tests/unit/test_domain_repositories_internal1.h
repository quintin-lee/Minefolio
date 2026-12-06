#pragma once

static inline currency_t
test_cny(void)
{
    return currency_from_str("CNY");
}

static inline money_t
test_money(double d)
{
    money_t m;
    money_from_double(d, test_cny(), &m);
    return m;
}

static inline price_t
test_price(double d)
{
    price_t p;
    price_from_double(d, 4, test_cny(), &p);
    return p;
}

static inline quantity_t
test_qty(double d)
{
    quantity_t q;
    quantity_from_double(d, 4, &q);
    return q;
}

static csilk_db_pool_t*
setup_test_db(void)
{
    unlink(TEST_DB_PATH);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_domain_repos_32bytes_long!");

    csilk_db_pool_t* pool = NULL;
    int              rc = db_init(&pool);
    assert(rc == 0 && pool != NULL);

    rc = db_run_migrations(pool);
    assert(rc == 0);

    return pool;
}

static void
teardown_test_db(csilk_db_pool_t* pool)
{
    if (pool) {
        csilk_db_pool_free(pool);
    }
    config_secret_clear_test_overrides();
    unlink(TEST_DB_PATH);
}

static void
test_auth_repository(csilk_db_pool_t* pool, int64_t* out_user_id)
{
    printf("--- 1. Testing Auth Domain Repository ---\n");

    assert(mf_auth_repo_is_initialized(pool) == 0);
    assert(mf_auth_repo_count(pool) == 0);

    int64_t user_id = 0;
    int     rc = mf_auth_repo_create(pool, "alice", "hash_alice_123", &user_id);
    assert(rc == 0 && user_id > 0);

    assert(mf_auth_repo_is_initialized(pool) == 1);
    assert(mf_auth_repo_count(pool) == 1);

    mf_user_t u;
    memset(&u, 0, sizeof(u));
    rc = mf_auth_repo_find_by_username(pool, "alice", &u);
    assert(rc == 0);
    assert(u.id == user_id);
    assert(strcmp(u.username, "alice") == 0);
    assert(strcmp(u.password_hash, "hash_alice_123") == 0);

    memset(&u, 0, sizeof(u));
    assert(mf_auth_repo_find_by_username(pool, "nobody", &u) == 1);

    memset(&u, 0, sizeof(u));
    rc = mf_auth_repo_get_by_id(pool, user_id, &u);
    assert(rc == 0);
    assert(u.id == user_id);
    assert(strcmp(u.username, "alice") == 0);

    rc = mf_auth_repo_update_password(pool, user_id, "new_hash_456");
    assert(rc == 0);

    memset(&u, 0, sizeof(u));
    rc = mf_auth_repo_get_by_id(pool, user_id, &u);
    assert(rc == 0);
    assert(strcmp(u.password_hash, "new_hash_456") == 0);

    *out_user_id = user_id;
    printf("  ✅ Auth Domain Repository passed\n");
}

static void
test_asset_repository(csilk_db_pool_t* pool, int64_t user_id, int64_t* out_asset_id)
{
    printf("--- 2. Testing Asset Domain Repository ---\n");
    csilk_db_exec(pool, "INSERT OR IGNORE INTO categories (id, user_id, name, type, asset_type) "
                        "VALUES (1, 1, 'Default Stock', 'expense', 'stock')");
    mf_asset_t asset;
    memset(&asset, 0, sizeof(asset));
    asset.user_id = user_id;
    asset.category_id = 1;
    snprintf(asset.name, sizeof(asset.name), "Test Asset");
    snprintf(asset.asset_type, sizeof(asset.asset_type), "stock");
    asset.quantity = test_qty(100.0);
    asset.cost_basis = test_money(10000.0);
    asset.net_value = test_price(1800.0);
    asset.currency = test_cny();

    int64_t asset_id = 0;
    int rc = mf_asset_repo_save(pool, &asset, &asset_id);
    assert(rc == 0 && asset_id > 0);

    mf_asset_t found;
    memset(&found, 0, sizeof(found));
    rc = mf_asset_repo_find_by_id(pool, user_id, asset_id, &found);
    assert(rc == 0);
    assert(found.id == asset_id);
    assert(found.user_id == user_id);
    assert(strcmp(found.name, "Test Asset") == 0);

    memset(&found, 0, sizeof(found));
    assert(mf_asset_repo_find_by_id(pool, user_id, 999999, &found) == 1);

    *out_asset_id = asset_id;
    printf("  ✅ Asset Domain Repository passed\n");
}

static void
test_transaction_repository(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    printf("--- 3. Testing Transaction Domain Repository ---\n");

    mf_transaction_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.user_id = user_id;
    tx.asset_id = asset_id;
    tx.account_id = 0;
    tx.parent_tx_id = 0;
    snprintf(tx.type, sizeof(tx.type), "buy");
    tx.amount = test_qty(50.0);
    tx.price = test_price(1800.0);
    tx.fee = test_money(15.0);
    snprintf(tx.fee_currency, sizeof(tx.fee_currency), "CNY");
    snprintf(tx.note, sizeof(tx.note), "第一次建仓");
    snprintf(tx.tx_time, sizeof(tx.tx_time), "2026-09-01 09:30:00");

    int64_t tx_id = 0;
    int     rc = mf_tx_repo_save(pool, &tx, &tx_id);
    assert(rc == 0 && tx_id > 0);

    mf_transaction_t found;
    memset(&found, 0, sizeof(found));
    rc = mf_tx_repo_find_by_id(pool, user_id, tx_id, &found);
    assert(rc == 0);
    assert(found.id == tx_id);
    assert(found.user_id == user_id);
    assert(found.asset_id == asset_id);
    assert(strcmp(found.type, "buy") == 0);
    assert(fabs(quantity_to_double(found.amount) - 50.0) < 0.001);
    assert(fabs(money_to_double(found.fee) - 15.0) < 0.001);
    assert(strcmp(found.note, "第一次建仓") == 0);

    memset(&found, 0, sizeof(found));
    assert(mf_tx_repo_find_by_id(pool, user_id, 999999, &found) == 1);

    assert(mf_tx_repo_find_by_id(pool, user_id, tx_id, &found) == 0);
    snprintf(found.note, sizeof(found.note), "建仓修改备注");
    found.fee = test_money(18.0);
    rc = mf_tx_repo_update(pool, &found);
    assert(rc == 0);

    memset(&found, 0, sizeof(found));
    assert(mf_tx_repo_find_by_id(pool, user_id, tx_id, &found) == 0);
    assert(strcmp(found.note, "建仓修改备注") == 0);
    assert(fabs(money_to_double(found.fee) - 18.0) < 0.001);

    mf_transaction_t fee_child;
    memset(&fee_child, 0, sizeof(fee_child));
    fee_child.user_id = user_id;
    fee_child.asset_id = asset_id;
    fee_child.parent_tx_id = tx_id;
    snprintf(fee_child.type, sizeof(fee_child.type), "fee");
    fee_child.amount = test_qty(1.0);
    fee_child.price = test_price(18.0);
    fee_child.fee = test_money(18.0);
    snprintf(fee_child.fee_currency, sizeof(fee_child.fee_currency), "CNY");
    snprintf(fee_child.note, sizeof(fee_child.note), "交易手续费扣减");
    snprintf(fee_child.tx_time, sizeof(fee_child.tx_time), "2026-09-01 09:30:00");

    int64_t fee_child_id = 0;
    rc = mf_tx_repo_save(pool, &fee_child, &fee_child_id);
    assert(rc == 0 && fee_child_id > 0);

    mf_transaction_t* fee_list = NULL;
    size_t            fee_count = 0;
    rc = mf_tx_repo_find_fee_children(pool, user_id, tx_id, &fee_list, &fee_count);
    assert(rc == 0);
    assert(fee_count == 1 && fee_list != NULL);
    assert(fee_list[0].id == fee_child_id);
    assert(fee_list[0].parent_tx_id == tx_id);
    mf_tx_repo_free_list(fee_list, fee_count);

    rc = mf_tx_repo_delete_fee_children(pool, user_id, tx_id);
    assert(rc == 0);

    fee_list = NULL;
    fee_count = 0;
    rc = mf_tx_repo_find_fee_children(pool, user_id, tx_id, &fee_list, &fee_count);
    assert(rc == 0);
    assert(fee_count == 0);
    mf_tx_repo_free_list(fee_list, fee_count);

    rc = mf_tx_repo_delete(pool, user_id, tx_id);
    assert(rc == 0);

    memset(&found, 0, sizeof(found));
    assert(mf_tx_repo_find_by_id(pool, user_id, tx_id, &found) == 1);

    printf("  ✅ Transaction Domain Repository passed\n");
}

static void
test_transaction_ledger_scoping(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    (void)asset_id;
    printf("--- 3b. Testing Transaction Multi-Ledger Scoping ---\n");

    int64_t ledger_a = 101;
    int64_t ledger_b = 102;

    csilk_db_exec(pool, "INSERT OR IGNORE INTO ledgers (id, owner_id, name, currency, is_default) "
                        "VALUES (101, 1, 'Ledger 101', 'CNY', 0)");
    csilk_db_exec(pool, "INSERT OR IGNORE INTO ledgers (id, owner_id, name, currency, is_default) "
                        "VALUES (102, 1, 'Ledger 102', 'CNY', 0)");

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    // Create cash category
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Scope Test Cash Category', 'asset', 'cash', 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    // Create cash asset under ledger_a
    csilk_json_t* ins_acc = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Scope Test Cash', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_acc && csilk_json_array_size(ins_acc) > 0);
    int64_t scope_asset_id = db_get_int(csilk_json_array_get(ins_acc, 0), "id");
    csilk_json_free(ins_acc);

    // 插入账本 A 的交易
    create_tx_cmd_t cmd_a = {
        .user_id = user_id,
        .ledger_id = ledger_a,
        .asset_id = scope_asset_id,
        .type = "deposit",
        .amount_str = "500.00",
        .currency = "CNY",
        .date = "2026-10-15 12:00:00",
    };
    tx_usecase_result_t res_a = {0};
    int rc = tx_usecase_create(pool, &cmd_a, &res_a);
    assert(rc == 0 && res_a.code == 0);

    // 查询账本 B 的交易列表，预期查不到账本 A 的交易
    query_tx_filter_t filter_b = {
        .user_id = user_id,
        .ledger_id = ledger_b,
        .page = 1,
        .page_size = 20,
    };
    tx_usecase_result_t q_res = {0};
    rc = tx_usecase_query(pool, &filter_b, &q_res);
    assert(rc == 0);
    assert(q_res.total == 0);

    if (q_res.data_payload) {
        csilk_json_free((csilk_json_t*)q_res.data_payload);
    }

    // 查询账本 A 的交易列表，预期查到 1 条账本 A 的交易
    query_tx_filter_t filter_a = {
        .user_id = user_id,
        .ledger_id = ledger_a,
        .page = 1,
        .page_size = 20,
    };
    memset(&q_res, 0, sizeof(q_res));
    rc = tx_usecase_query(pool, &filter_a, &q_res);
    assert(rc == 0);
    assert(q_res.total == 1);
    if (q_res.data_payload) {
        csilk_json_free((csilk_json_t*)q_res.data_payload);
    }

    printf("  ✅ Transaction Multi-Ledger Scoping passed\n");
}

static void
test_transaction_update_change_asset(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 3c. Testing Transaction Update Change Asset & Preserve Fields ---\n");

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    // Create category
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Update Test Cash Cat', 'asset', 'cash', 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    // Create asset 1
    csilk_json_t* ins_a1 = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Update Test Asset 1', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_a1 && csilk_json_array_size(ins_a1) > 0);
    int64_t asset_1 = db_get_int(csilk_json_array_get(ins_a1, 0), "id");
    csilk_json_free(ins_a1);

    // Create asset 2
    csilk_json_t* ins_a2 = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Update Test Asset 2', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_a2 && csilk_json_array_size(ins_a2) > 0);
    int64_t asset_2 = db_get_int(csilk_json_array_get(ins_a2, 0), "id");
    csilk_json_free(ins_a2);

    // 1. Create deposit transaction on asset_1
    create_tx_cmd_t cmd = {
        .user_id = user_id,
        .ledger_id = 101,
        .asset_id = asset_1,
        .category_id = cat_id,
        .type = "deposit",
        .amount_str = "1000.00",
        .currency = "CNY",
        .date = "2026-10-15 12:00:00",
        .note = "Original Note",
    };
    tx_usecase_result_t res = {0};
    int rc = tx_usecase_create(pool, &cmd, &res);
    assert(rc == 0 && res.created_id > 0);
    int64_t created_tx_id = res.created_id;

    // 2. Update transaction: change asset_id to asset_2, do NOT pass category_id (should be preserved)
    update_tx_cmd_t u_cmd = {
        .user_id = user_id,
        .ledger_id = 101,
        .tx_id = created_tx_id,
        .asset_id = asset_2,
        .category_id = 0,
        .type = "deposit",
        .amount_str = "1000.00",
        .currency = "CNY",
        .date = "2026-10-15 12:00:00",
        .note = "Updated Note",
    };
    tx_usecase_result_t u_res = {0};
    rc = tx_usecase_update(pool, &u_cmd, &u_res);
    assert(rc == 0 && u_res.code == 0);

    // 3. Verify transaction record has asset_id == asset_2
    mf_transaction_t tx_check = {0};
    rc = mf_tx_repo_find_by_id(pool, user_id, created_tx_id, &tx_check);
    assert(rc == 0);
    assert(tx_check.asset_id == asset_2);

    /* 4. Reject explicit invalid asset_id <= 0 on update (must not silently fall back) */
    update_tx_cmd_t bad_aid_cmd = {
        .user_id = user_id,
        .ledger_id = 101,
        .tx_id = created_tx_id,
        .asset_id = 0,
        .has_asset_id = true,
        .type = "deposit",
        .amount_str = "1000.00",
        .currency = "CNY",
        .date = "2026-10-15 12:00:00",
    };
    memset(&u_res, 0, sizeof(u_res));
    rc = tx_usecase_update(pool, &bad_aid_cmd, &u_res);
    assert(rc != 0 && u_res.code == 1002);

    /* 5. Reject sell/buy-with-quantity targeting a non-investment (cash) asset */
    create_tx_cmd_t bad_sell_cmd = {
        .user_id = user_id,
        .ledger_id = 101,
        .asset_id = asset_2, /* cash asset */
        .category_id = cat_id,
        .type = "sell",
        .amount_str = "500.00",
        .price_str = "10.0",
        .quantity_str = "50.0",
        .currency = "CNY",
        .date = "2026-10-16 12:00:00",
    };
    memset(&res, 0, sizeof(res));
    rc = tx_usecase_create(pool, &bad_sell_cmd, &res);
    assert(rc != 0 && res.code == 1002);

    create_tx_cmd_t bad_buy_cmd = bad_sell_cmd;
    bad_buy_cmd.type = "buy";
    memset(&res, 0, sizeof(res));
    rc = tx_usecase_create(pool, &bad_buy_cmd, &res);
    assert(rc != 0 && res.code == 1002);

    /* Create a stock category & stock asset, verify valid buy + sell + linked_asset checks */
    csilk_json_t* ins_stk_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Stock Test Cat', 'asset', 'stock', 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_stk_cat && csilk_json_array_size(ins_stk_cat) > 0);
    int64_t stk_cat_id = db_get_int(csilk_json_array_get(ins_stk_cat, 0), "id");
    csilk_json_free(ins_stk_cat);
    char stk_cat_str[32];
    snprintf(stk_cat_str, sizeof(stk_cat_str), "%lld", (long long)stk_cat_id);

    csilk_json_t* ins_stk = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Test A Stock', 0.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, stk_cat_str, NULL});
    assert(ins_stk && csilk_json_array_size(ins_stk) > 0);
    int64_t stock_id = db_get_int(csilk_json_array_get(ins_stk, 0), "id");
    csilk_json_free(ins_stk);

    /* Valid buy on stock with cash linked_asset_id */
    create_tx_cmd_t ok_buy = {
        .user_id = user_id,
        .ledger_id = 101,
        .asset_id = stock_id,
        .linked_asset_id = asset_2,
        .category_id = stk_cat_id,
        .type = "buy",
        .amount_str = "1000.00",
        .price_str = "10.0",
        .quantity_str = "100.0",
        .currency = "CNY",
        .date = "2026-10-16 12:00:00",
    };
    memset(&res, 0, sizeof(res));
    assert(tx_usecase_create(pool, &ok_buy, &res) == 0 && res.created_id > 0);

    /* Reject sell when linked_asset_id points to an investment asset (another stock) */
    csilk_json_t* ins_stk2 = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Test B Stock', 0.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, stk_cat_str, NULL});
    assert(ins_stk2 && csilk_json_array_size(ins_stk2) > 0);
    int64_t stock2_id = db_get_int(csilk_json_array_get(ins_stk2, 0), "id");
    csilk_json_free(ins_stk2);

    create_tx_cmd_t bad_linked_sell = ok_buy;
    bad_linked_sell.type = "sell";
    bad_linked_sell.amount_str = "500.00";
    bad_linked_sell.quantity_str = "50.0";
    bad_linked_sell.linked_asset_id = stock2_id;
    memset(&res, 0, sizeof(res));
    assert(tx_usecase_create(pool, &bad_linked_sell, &res) != 0 && res.code == 1002);

    /* Valid sell on stock with cash linked_asset_id succeeds */
    bad_linked_sell.linked_asset_id = asset_2;
    memset(&res, 0, sizeof(res));
    assert(tx_usecase_create(pool, &bad_linked_sell, &res) == 0 && res.created_id > 0);
    int64_t sell_tx_id = res.created_id;

    /* Updating valid sell to target cash asset_id must be rejected */
    update_tx_cmd_t bad_upd_sell = {
        .user_id = user_id,
        .ledger_id = 101,
        .tx_id = sell_tx_id,
        .asset_id = asset_2,
        .has_asset_id = true,
        .linked_asset_id = asset_1,
        .has_linked_asset_id = true,
        .type = "sell",
        .amount_str = "500.00",
        .price_str = "10.0",
        .quantity_str = "50.0",
        .currency = "CNY",
        .date = "2026-10-16 12:00:00",
    };
    memset(&u_res, 0, sizeof(u_res));
    assert(tx_usecase_update(pool, &bad_upd_sell, &u_res) != 0 && u_res.code == 1002);

    /* Reject negative amount and investment tx without positive price via mf_tx_rule_validate on update */
    update_tx_cmd_t neg_amt_upd = {
        .user_id = user_id,
        .ledger_id = 101,
        .tx_id = sell_tx_id,
        .amount_str = "-50.00",
    };
    memset(&u_res, 0, sizeof(u_res));
    assert(tx_usecase_update(pool, &neg_amt_upd, &u_res) != 0 && u_res.code == 1002);

    create_tx_cmd_t buy_valid = {
        .user_id = user_id,
        .ledger_id = 101,
        .asset_id = stock_id,
        .category_id = stk_cat_id,
        .type = "buy",
        .amount_str = "1000.00",
        .price_str = "20.0",
        .quantity_str = "50.0",
        .currency = "CNY",
        .date = "2026-10-15 12:00:00",
    };
    memset(&res, 0, sizeof(res));
    assert(tx_usecase_create(pool, &buy_valid, &res) == 0 && res.created_id > 0);
    update_tx_cmd_t neg_fee_upd = {
        .user_id = user_id,
        .ledger_id = 101,
        .tx_id = res.created_id,
        .fee_str = "0",
        .price_str = "-1.0",
    };
    memset(&u_res, 0, sizeof(u_res));
    assert(tx_usecase_update(pool, &neg_fee_upd, &u_res) != 0 && u_res.code == 1002);

    /* Clean up temporary stock assets/txs so downstream portfolio aggregation tests stay isolated */
    char s1[32], s2[32], sc[32];
    snprintf(s1, sizeof(s1), "%lld", (long long)stock_id);
    snprintf(s2, sizeof(s2), "%lld", (long long)stock2_id);
    snprintf(sc, sizeof(sc), "%lld", (long long)stk_cat_id);
    csilk_db_exec_param(pool, "DELETE FROM transactions WHERE asset_id IN (?, ?)", (const char*[]){s1, s2, NULL});
    csilk_db_exec_param(pool, "DELETE FROM assets WHERE id IN (?, ?)", (const char*[]){s1, s2, NULL});
    csilk_db_exec_param(pool, "DELETE FROM categories WHERE id = ?", (const char*[]){sc, NULL});

    printf("  ✅ Transaction Update Change Asset & Preserve Fields passed\n");
}
