#pragma once

static void
seed_test_user_and_assets(csilk_db_pool_t* pool,
                          int64_t          user_id,
                          int64_t*         out_a1,
                          int64_t*         out_a2,
                          int64_t*         out_cat)
{
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO users (id, username, password) VALUES (?, 'batch_user', 'hash')",
        (const char*[]){uid_str, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (id, owner_id, name, is_default) VALUES (1, ?, '默认账本', 1)",
        (const char*[]){uid_str, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO accounts (id, user_id, ledger_id, name, institution) VALUES (1, ?, 1, '默认账户', 'cash_wallet')",
        (const char*[]){uid_str, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (id, user_id, name, type, icon) VALUES (10, ?, '餐饮', "
        "'expense', '')",
        (const char*[]){uid_str, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (id, user_id, category_id, account_id, name, current_value, currency, "
        "ledger_id) VALUES (101, ?, 10, 1, '现金钱包', 1000.0, 'CNY', 1)",
        (const char*[]){uid_str, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (id, user_id, category_id, account_id, name, current_value, currency, "
        "ledger_id) VALUES (102, ?, 10, 1, '银行卡', 500.0, 'CNY', 1)",
        (const char*[]){uid_str, NULL}));

    if (out_a1) {
        *out_a1 = 101;
    }
    if (out_a2) {
        *out_a2 = 102;
    }
    if (out_cat) {
        *out_cat = 10;
    }
}

static double
get_asset_balance(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    char uid_str[32], aid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    csilk_json_t* res = csilk_db_query_param_json(
        pool,
        "SELECT current_value FROM assets WHERE id=? AND user_id=?",
        (const char*[]){aid_str, uid_str, NULL});
    double val = 0.0;
    if (res && csilk_json_array_size(res) > 0) {
        val = db_get_num(csilk_json_array_get(res, 0), "current_value");
    }
    if (res) {
        csilk_json_free(res);
    }
    return val;
}

static csilk_json_t*
create_sample_actions_a(void)
{
    csilk_json_t* arr = csilk_json_array();

    csilk_json_t* act1 = csilk_json_object();
    csilk_json_add_string(act1, "type", "daily_expense");
    csilk_json_add_number(act1, "amount", 45.0);
    csilk_json_add_number(act1, "category_id", 3.0);
    csilk_json_add_number(act1, "asset_id", 1.0);
    csilk_json_add_string(act1, "note", "Lunch");
    csilk_json_array_append(arr, act1);

    csilk_json_t* act2 = csilk_json_object();
    csilk_json_add_string(act2, "type", "transfer");
    csilk_json_add_number(act2, "amount", 200.0);
    csilk_json_add_number(act2, "from_asset_id", 1.0);
    csilk_json_add_number(act2, "to_asset_id", 2.0);
    csilk_json_add_string(act2, "note", "Savings");
    csilk_json_array_append(arr, act2);

    return arr;
}

static csilk_json_t*
create_sample_actions_b(void)
{
    /* Identical content to A, newly allocated */
    return create_sample_actions_a();
}
