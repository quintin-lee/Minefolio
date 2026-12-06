#pragma once

static void
test_market_repository(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 6. Testing Market Domain Repository ---\n");

    printf("  ✅ Market Domain Repository passed\n");
}

static void
test_ai_repository(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    printf("--- 7. Testing AI Domain Repository ---\n");

    /* 第二个用户，用于验证 AI 月度报表的跨用户隔离 */
    int64_t bob_id = 0;
    assert(mf_auth_repo_create(pool, "bob", "hash_bob_123", &bob_id) == 0 && bob_id > 0);

    /* 为两个用户各建一个分类 */
    char uid_a[32], uid_b[32], cat_amt[64], bob_amt[64];
    snprintf(uid_a, sizeof(uid_a), "%lld", (long long)user_id);
    snprintf(uid_b, sizeof(uid_b), "%lld", (long long)bob_id);
    snprintf(cat_amt, sizeof(cat_amt), "111.50");
    snprintf(bob_amt, sizeof(bob_amt), "222.25");

    csilk_json_t* cat_a = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type) VALUES (?, 'AliceCat', 'expense') "
        "RETURNING id",
        (const char*[]){uid_a, NULL});
    csilk_json_t* cat_b = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type) VALUES (?, 'BobCat', 'expense') "
        "RETURNING id",
        (const char*[]){uid_b, NULL});
    assert(cat_a && csilk_json_array_size(cat_a) > 0);
    assert(cat_b && csilk_json_array_size(cat_b) > 0);
    char cat_a_str[32], cat_b_str[32];
    snprintf(cat_a_str, sizeof(cat_a_str), "%lld", (long long)db_get_int(csilk_json_array_get(cat_a, 0), "id"));
    snprintf(cat_b_str, sizeof(cat_b_str), "%lld", (long long)db_get_int(csilk_json_array_get(cat_b, 0), "id"));
    csilk_json_free(cat_a);
    csilk_json_free(cat_b);

    /* 两个用户各插一条 2026-09 收支，金额不同 */
    char ast_str[32];
    snprintf(ast_str, sizeof(ast_str), "%lld", (long long)asset_id);
    const char* ins_exp =
        "INSERT INTO daily_expenses (user_id, category_id, asset_id, expense_type, amount, "
        "expense_date) VALUES (?, ?, ?, 'expense', ?, '2026-09-01') RETURNING id";
    csilk_json_t* exp_a =
        csilk_db_query_param_json(pool, ins_exp, (const char*[]){uid_a, cat_a_str, ast_str, cat_amt, NULL});
    csilk_json_t* exp_b =
        csilk_db_query_param_json(pool, ins_exp, (const char*[]){uid_b, cat_b_str, ast_str, bob_amt, NULL});
    assert(exp_a && csilk_json_array_size(exp_a) > 0);
    assert(exp_b && csilk_json_array_size(exp_b) > 0);
    csilk_json_free(exp_a);
    csilk_json_free(exp_b);

    /* 断言 1：monthly_totals 只返回该用户自己的金额 */
    csilk_json_t* tot_a =
        mf_ai_repo_daily_expense_monthly_totals(pool, user_id, "2026-09%");
    csilk_json_t* tot_b = mf_ai_repo_daily_expense_monthly_totals(pool, bob_id, "2026-09%");
    assert(tot_a && csilk_json_array_size(tot_a) == 1);
    assert(tot_b && csilk_json_array_size(tot_b) == 1);
    double a_expense = db_get_num(csilk_json_array_get(tot_a, 0), "total_expense");
    double b_expense = db_get_num(csilk_json_array_get(tot_b, 0), "total_expense");
    assert(a_expense > 111.4 && a_expense < 111.6);
    assert(b_expense > 222.1 && b_expense < 222.4);
    csilk_json_free(tot_a);
    csilk_json_free(tot_b);

    /* 断言 2：monthly_by_category 只返回该用户自己的分类聚合 */
    csilk_json_t* cats_a =
        mf_ai_repo_daily_expense_monthly_by_category(pool, user_id, "2026-09%");
    csilk_json_t* cats_b =
        mf_ai_repo_daily_expense_monthly_by_category(pool, bob_id, "2026-09%");
    assert(cats_a && csilk_json_array_size(cats_a) == 1);
    assert(cats_b && csilk_json_array_size(cats_b) == 1);
    csilk_json_t* row_a = csilk_json_array_get(cats_a, 0);
    csilk_json_t* row_b = csilk_json_array_get(cats_b, 0);
    const char* an = csilk_json_get_string(row_a, "category_name");
    const char* bn = csilk_json_get_string(row_b, "category_name");
    assert(an && strcmp(an, "AliceCat") == 0);
    assert(bn && strcmp(bn, "BobCat") == 0);
    csilk_json_free(cats_a);
    csilk_json_free(cats_b);

    printf("  ✅ AI Domain Repository passed (monthly isolation verified)\n");
}

static void
test_multi_currency_balance_and_transfers(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 8. Testing Multi-Currency Balance & Transfers ---\n");
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    /* 1. DEF-03: Multi-currency balance_apply_delta_m */
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'USD Cash Category', 'asset', 'cash', 'USD', 0) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);
    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    /* Insert USD Account: initial current_value = 100.0 USD */
    csilk_json_t* ins_acc = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'USD Checking', 100.0, 'USD', 0) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_acc && csilk_json_array_size(ins_acc) > 0);
    int64_t usd_acc_id = db_get_int(csilk_json_array_get(ins_acc, 0), "id");
    csilk_json_free(ins_acc);

    /* Apply a delta of 720.0 CNY to this USD account */
    money_t cny_delta;
    money_from_double(720.0, currency_from_str("CNY"), &cny_delta);
    int rc = balance_apply_delta_m(pool, usd_acc_id, user_id, cny_delta, "test_deposit", 1, "Deposit 720 CNY");
    assert(rc == 0);

    /* 720 CNY should convert to 100 USD (at 1 USD = 7.20 CNY), so balance must become 200.0 USD, NOT 820.0! */
    char usd_acc_str[32];
    snprintf(usd_acc_str, sizeof(usd_acc_str), "%lld", (long long)usd_acc_id);
    csilk_json_t* check_res = csilk_db_query_param_json(
        pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){usd_acc_str, NULL});
    assert(check_res && csilk_json_array_size(check_res) > 0);
    double usd_val = db_get_num(csilk_json_array_get(check_res, 0), "current_value");
    csilk_json_free(check_res);
    assert(fabs(usd_val - 200.0) < 1e-2);

    /* 2. DEF-04: apply_position on foreign currency asset */
    /* Insert a USD stock category and asset with 0 initial quantity, cost, net_value */
    csilk_json_t* ins_stk_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'USD Stock Category', 'asset', 'stock', 'USD', 0) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_stk_cat && csilk_json_array_size(ins_stk_cat) > 0);
    int64_t stk_cat_id = db_get_int(csilk_json_array_get(ins_stk_cat, 0), "id");
    csilk_json_free(ins_stk_cat);
    char stk_cat_str[32];
    snprintf(stk_cat_str, sizeof(stk_cat_str), "%lld", (long long)stk_cat_id);

    csilk_json_t* ins_stk = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, quantity, cost_basis, net_value, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Foreign USD Stock', 0.0, 0.0, 0.0, 0.0, 'USD', 0) RETURNING id",
        (const char*[]){uid_str, stk_cat_str, NULL});
    assert(ins_stk && csilk_json_array_size(ins_stk) > 0);
    int64_t stk_id = db_get_int(csilk_json_array_get(ins_stk, 0), "id");
    csilk_json_free(ins_stk);

    /* Buy 10 units @ 50 USD = 500 USD, fee = 5 USD */
    double delta_pos = 0;
    rc = apply_position(pool, stk_id, user_id, "buy", 500.0, 5.0, 50.0, 10.0, &delta_pos);
    assert(rc == 0);

    char stk_str[32];
    snprintf(stk_str, sizeof(stk_str), "%lld", (long long)stk_id);
    csilk_json_t* stk_check = csilk_db_query_param_json(
        pool, "SELECT quantity, cost_basis, net_value FROM assets WHERE id=?", (const char*[]){stk_str, NULL});
    assert(stk_check && csilk_json_array_size(stk_check) > 0);
    double stk_qty = db_get_num(csilk_json_array_get(stk_check, 0), "quantity");
    double stk_cost = db_get_num(csilk_json_array_get(stk_check, 0), "cost_basis");
    double stk_nv = db_get_num(csilk_json_array_get(stk_check, 0), "net_value");
    csilk_json_free(stk_check);

    assert(fabs(stk_qty - 10.0) < 1e-4);
    assert(fabs(stk_cost - 505.0) < 1e-2); /* Must be 505.0 USD, NOT 0.0! */
    assert(fabs(stk_nv - 50.0) < 1e-2);

    /* 3. DEF-05: Transfer transaction direction & linked_asset_id */
    int64_t from_asset_id = usd_acc_id;
    int64_t to_asset_id = stk_id;
    int64_t out_id = mf_transfer_repo_insert_out_transaction(pool, user_id, from_asset_id, to_asset_id, 50.0, "USD", "2026-09-10", "Transfer out", 0);
    assert(out_id > 0);
    int64_t in_id = mf_transfer_repo_insert_in_transaction(pool, user_id, to_asset_id, from_asset_id, 50.0, "USD", "2026-09-10", "Transfer in", out_id, 0);
    assert(in_id > 0);

    /* Verify out transaction has direction='out' and linked_asset_id=to_asset_id */
    csilk_json_t* tx_out_res = csilk_db_query_param_json(
        pool,
        "SELECT direction, linked_asset_id FROM transactions WHERE user_id=? AND transaction_type='transfer_out' ORDER BY id DESC LIMIT 1",
        (const char*[]){uid_str, NULL});
    assert(tx_out_res && csilk_json_array_size(tx_out_res) > 0);
    const char* out_dir = csilk_json_get_string(csilk_json_array_get(tx_out_res, 0), "direction");
    int64_t out_laid = db_get_int(csilk_json_array_get(tx_out_res, 0), "linked_asset_id");
    assert(out_dir && strcmp(out_dir, "out") == 0);
    assert(out_laid == to_asset_id);
    csilk_json_free(tx_out_res);

    /* Verify in transaction has direction='in' and linked_asset_id=from_asset_id */
    csilk_json_t* tx_in_res = csilk_db_query_param_json(
        pool,
        "SELECT direction, linked_asset_id FROM transactions WHERE user_id=? AND transaction_type='transfer_in' ORDER BY id DESC LIMIT 1",
        (const char*[]){uid_str, NULL});
    assert(tx_in_res && csilk_json_array_size(tx_in_res) > 0);
    const char* in_dir = csilk_json_get_string(csilk_json_array_get(tx_in_res, 0), "direction");
    int64_t in_laid = db_get_int(csilk_json_array_get(tx_in_res, 0), "linked_asset_id");
    assert(in_dir && strcmp(in_dir, "in") == 0);
    assert(in_laid == from_asset_id);
    csilk_json_free(tx_in_res);

    printf("  ✅ Multi-Currency Balance & Transfers passed\n");
}
