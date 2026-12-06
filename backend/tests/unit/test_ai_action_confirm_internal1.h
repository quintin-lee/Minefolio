#pragma once

static void
init_test_db(const char* db_path, csilk_db_pool_t** out_pool)
{
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_action_confirm_jwt_secret_32bytes", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);
    *out_pool = pool;
}


static void
seed_user_and_assets(csilk_db_pool_t* pool,
                     int64_t          user_id,
                     int64_t*         out_a1,
                     int64_t*         out_a2,
                     int64_t*         out_cat)
{
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO users (id, username, password) VALUES (?, 'action_test_user', 'hash')",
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
        "INSERT INTO categories (id, user_id, name, type, icon) VALUES (10, ?, '餐饮美食', 'expense', '')",
        (const char*[]){uid_str, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (id, user_id, category_id, account_id, name, current_value, currency, ledger_id) "
        "VALUES (101, ?, 10, 1, '现金钱包', 1000.0, 'CNY', 1)",
        (const char*[]){uid_str, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (id, user_id, category_id, account_id, name, current_value, currency, ledger_id) "
        "VALUES (102, ?, 10, 1, '招商储蓄卡', 2000.0, 'CNY', 1)",
        (const char*[]){uid_str, NULL}));

    if (out_a1) *out_a1 = 101;
    if (out_a2) *out_a2 = 102;
    if (out_cat) *out_cat = 10;
}
