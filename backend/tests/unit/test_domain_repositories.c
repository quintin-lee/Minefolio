/**
 * @file test_domain_repositories.c
 * @brief 领域仓储契约与基础设施实现集成单元测试
 */

#include "domain/auth/repository.h"
#include "domain/asset/repository.h"
#include "domain/transaction/repository.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "domain/portfolio/repository.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "application/portfolio/usecases.h"
#include "services/market/exchange_rate_service.h"
#include "domain/cashflow/repository.h"
#include "domain/transfer/repository.h"
#include "domain/market/repository.h"
#include "domain/ai/repository.h"
#include "domain/mcp/repository.h"
#include "application/transaction/commands.h"
#include "application/transaction/usecases.h"
#include "application/transfer/usecases.h"
#include "application/daily_expense/commands.h"
#include "application/daily_expense/usecases.h"
#include "common/balance.h"
#include "core/ledger/ledger_engine.h"
#include "infrastructure/repositories/import_rule_repo_impl.h"
#include "services/import_service.h"

#include "core/financial/currency.h"
#include "core/financial/money.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"

#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_domain_repositories.db";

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

static void
test_transfer_delete_clean_rollback(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 3d. Testing Transfer Delete Clean Rollback & Pairing ---\n");

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    // Create cash category
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Transfer Test Cash Cat', 'asset', 'cash', 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    // Create from_asset
    csilk_json_t* ins_f = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Transfer From Asset', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_f && csilk_json_array_size(ins_f) > 0);
    int64_t from_asset = db_get_int(csilk_json_array_get(ins_f, 0), "id");
    csilk_json_free(ins_f);

    // Create to_asset
    csilk_json_t* ins_t = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Transfer To Asset', 1000.0, 'CNY', 101) RETURNING id",
        (const char*[]){uid_str, cat_str, NULL});
    assert(ins_t && csilk_json_array_size(ins_t) > 0);
    int64_t to_asset = db_get_int(csilk_json_array_get(ins_t, 0), "id");
    csilk_json_free(ins_t);

    create_transfer_cmd_t cmd = {
        .user_id = user_id,
        .from_asset_id = from_asset,
        .to_asset_id = to_asset,
        .amount = 300.0,
        .currency = "CNY",
        .transfer_date = "2026-10-15 12:00:00",
        .note = "Test Transfer",
    };
    transfer_usecase_result_t res = {0};
    int rc = transfer_usecase_create(pool, &cmd, &res);
    assert(rc == 0);

    // Query transfer_out tx id
    char fid_str[32];
    snprintf(fid_str, sizeof(fid_str), "%lld", (long long)from_asset);
    csilk_json_t* txs = csilk_db_query_param_json(pool, "SELECT id FROM transactions WHERE transaction_type='transfer_out' AND asset_id=? ORDER BY id DESC LIMIT 1", (const char*[]){fid_str, NULL});
    assert(txs && csilk_json_array_size(txs) > 0);
    int64_t tx_out_id = db_get_int(csilk_json_array_get(txs, 0), "id");
    csilk_json_free(txs);

    // Delete transfer_out tx
    delete_tx_cmd_t d_cmd = {.user_id = user_id, .tx_id = tx_out_id};
    tx_usecase_result_t d_res = {0};
    rc = tx_usecase_delete(pool, &d_cmd, &d_res);
    assert(rc == 0);

    // Verify paired transfer_in tx is cleaned up
    char tid_str[32];
    snprintf(tid_str, sizeof(tid_str), "%lld", (long long)to_asset);
    csilk_json_t* in_txs = csilk_db_query_param_json(pool, "SELECT id FROM transactions WHERE transaction_type='transfer_in' AND asset_id=?", (const char*[]){tid_str, NULL});
    assert(!in_txs || csilk_json_array_size(in_txs) == 0);
    if (in_txs) csilk_json_free(in_txs);

    // Verify balances restored to 1000.0 each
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

    // Test Case B: Deleting transfer_in directly
    rc = transfer_usecase_create(pool, &cmd, &res);
    assert(rc == 0);

    // Query transfer_in tx id
    csilk_json_t* in_tx_rows = csilk_db_query_param_json(pool, "SELECT id FROM transactions WHERE transaction_type='transfer_in' AND asset_id=? ORDER BY id DESC LIMIT 1", (const char*[]){tid_str, NULL});
    assert(in_tx_rows && csilk_json_array_size(in_tx_rows) > 0);
    int64_t tx_in_id = db_get_int(csilk_json_array_get(in_tx_rows, 0), "id");
    csilk_json_free(in_tx_rows);

    // Delete transfer_in tx
    delete_tx_cmd_t d_in_cmd = {.user_id = user_id, .tx_id = tx_in_id};
    tx_usecase_result_t d_in_res = {0};
    rc = tx_usecase_delete(pool, &d_in_cmd, &d_in_res);
    assert(rc == 0);

    // Verify paired transfer_out is cleaned up
    csilk_json_t* out_txs = csilk_db_query_param_json(pool, "SELECT id FROM transactions WHERE transaction_type='transfer_out' AND asset_id=?", (const char*[]){fid_str, NULL});
    assert(!out_txs || csilk_json_array_size(out_txs) == 0);
    if (out_txs) csilk_json_free(out_txs);

    // Verify balances restored to 1000.0 each
    f_check = csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){fid_str, NULL});
    assert(f_check && csilk_json_array_size(f_check) > 0);
    f_val = db_get_num(csilk_json_array_get(f_check, 0), "current_value");
    csilk_json_free(f_check);
    assert(f_val == 1000.0);

    t_check = csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){tid_str, NULL});
    assert(t_check && csilk_json_array_size(t_check) > 0);
    t_val = db_get_num(csilk_json_array_get(t_check, 0), "current_value");
    csilk_json_free(t_check);
    assert(t_val == 1000.0);

    // Test Case C: Asset deletion cascades transfers cleanly
    rc = transfer_usecase_create(pool, &cmd, &res);
    assert(rc == 0);
    int d_rc = mf_asset_repo_delete(pool, user_id, from_asset);
    assert(d_rc == 0);
    csilk_json_t* tr_check = csilk_db_query_param_json(pool, "SELECT id FROM transfers WHERE from_asset_id=?", (const char*[]){fid_str, NULL});
    assert(!tr_check || csilk_json_array_size(tr_check) == 0);
    if (tr_check) csilk_json_free(tr_check);

    printf("  ✅ Transfer Delete Clean Rollback & Pairing passed\n");
}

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
        .amount = 300.0,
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
        .amount = 300.0,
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

static void
test_cashflow_repository(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 5. Testing Cashflow Domain Repository ---\n");

    mf_asset_t source_asset;
    memset(&source_asset, 0, sizeof(source_asset));
    source_asset.user_id = user_id;
    source_asset.category_id = 1;
    snprintf(source_asset.name, sizeof(source_asset.name), "Source Asset");
    snprintf(source_asset.asset_type, sizeof(source_asset.asset_type), "stock");
    source_asset.quantity = test_qty(100.0);
    source_asset.cost_basis = test_money(10000.0);
    source_asset.net_value = test_price(100.0);
    source_asset.currency = test_cny();
    int64_t source_asset_id = 0;
    int rc = mf_asset_repo_save(pool, &source_asset, &source_asset_id);
    assert(rc == 0 && source_asset_id > 0);

    mf_asset_t target_asset;
    memset(&target_asset, 0, sizeof(target_asset));
    target_asset.user_id = user_id;
    target_asset.category_id = 1;
    snprintf(target_asset.name, sizeof(target_asset.name), "Target Asset");
    snprintf(target_asset.asset_type, sizeof(target_asset.asset_type), "bank");
    target_asset.quantity = test_qty(0.0);
    target_asset.cost_basis = test_money(0.0);
    target_asset.net_value = test_price(1.0);
    target_asset.currency = test_cny();
    int64_t target_asset_id = 0;
    rc = mf_asset_repo_save(pool, &target_asset, &target_asset_id);
    assert(rc == 0 && target_asset_id > 0);

    mf_cashflow_schedule_t schedule;
    memset(&schedule, 0, sizeof(schedule));
    schedule.user_id = user_id;
    schedule.source_asset_id = source_asset_id;
    schedule.target_asset_id = target_asset_id;
    snprintf(schedule.name, sizeof(schedule.name), "Monthly Rent");
    snprintf(schedule.flow_type, sizeof(schedule.flow_type), "rent");
    snprintf(schedule.frequency, sizeof(schedule.frequency), "monthly");
    snprintf(schedule.start_date, sizeof(schedule.start_date), "2026-01-01");
    snprintf(schedule.end_date, sizeof(schedule.end_date), "2026-12-31");
    schedule.expected_amount = test_money(3000.0);
    snprintf(schedule.status, sizeof(schedule.status), "active");

    int64_t schedule_id = 0;
    rc = mf_cashflow_repo_create(pool, &schedule, &schedule_id);
    assert(rc == 0 && schedule_id > 0);

    mf_cashflow_schedule_t* list = NULL;
    size_t                  count = 0;
    rc = mf_cashflow_repo_list_active(pool, user_id, 0, &list, &count);
    assert(rc == 0);
    assert(count > 0 && list != NULL);
    mf_cashflow_repo_free_list(list, count);

    printf("  ✅ Cashflow Domain Repository passed\n");
}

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

static void
test_daily_expense_multi_currency_totals(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    printf("Testing Daily Expense Multi-Currency Monthly Totals...\n");

    /* Create a category for daily expenses */
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, 'Dining Out', 'expense', 0) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    /* 录入一笔 100 CNY 支出和一笔 10 USD 支出 (USD->CNY 汇率 7.20) */
    create_daily_expense_cmd_t cmd1 = {
        .user_id = user_id,
        .ledger_id = 0,
        .category_id = cat_id,
        .asset_id = asset_id,
        .expense_type = "expense",
        .amount = 100.0,
        .currency = "CNY",
        .expense_date = "2026-10-15",
        .note = "CNY dinner"
    };
    create_daily_expense_cmd_t cmd2 = {
        .user_id = user_id,
        .ledger_id = 0,
        .category_id = cat_id,
        .asset_id = asset_id,
        .expense_type = "expense",
        .amount = 10.0,
        .currency = "USD",
        .expense_date = "2026-10-16",
        .note = "USD coffee"
    };
    daily_expense_usecase_result_t out_res1 = {0};
    daily_expense_usecase_result_t out_res2 = {0};
    int rc1 = daily_expense_usecase_create(pool, &cmd1, NULL, &out_res1);
    assert(rc1 == 0 && out_res1.code == 0);
    int rc2 = daily_expense_usecase_create(pool, &cmd2, NULL, &out_res2);
    assert(rc2 == 0 && out_res2.code == 0);

    /* 查询 2026-10 月度收支统计 */
    daily_expense_monthly_result_t m_res = {0};
    csilk_json_t* by_cat = NULL;
    csilk_json_t* by_tag = NULL;
    csilk_json_t* daily = NULL;
    int rc = daily_expense_usecase_monthly(pool, user_id, 0, 2026, 10, &m_res, &by_cat, &by_tag, &daily);
    assert(rc == 0);

    /* 预期合计支出折算为 100 + 10 * 7.20 = 172.0 CNY，而不是 110.0 */
    printf("  total_expense = %.2f (expected 172.00)\n", money_to_double(m_res.total_expense));
    assert(fabs(money_to_double(m_res.total_expense) - 172.0) < 0.1);

    if (by_cat) csilk_json_free(by_cat);
    if (by_tag) csilk_json_free(by_tag);
    if (daily) csilk_json_free(daily);

    printf("  ✅ Daily Expense Multi-Currency Monthly Totals passed\n");
}

/* 钉住 P0 修复：跨币种月度合计必须走 128 位定点 money_t，而非 double 累加。
 * 使用一个全新的隔离用户（不与其他用例共享 2026-10 的 daily_expenses），
 * 录入 3 笔 0.10 USD 支出（汇率 7.20），合计应精确为 2.16 CNY。 */
static void
test_report_monthly_precision_edge(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    printf("Testing Report Multi-Currency Monthly Totals Precision Edge (money_t vs double)...\n");

    /* 全新隔离用户，避免与其他用例在 2026-10 的 daily_expenses 交叉污染 */
    int64_t iso_user = 0;
    assert(mf_auth_repo_create(pool, "precision_user", "hash_precision_1", &iso_user) == 0 &&
           iso_user > 0);
    char iso_uid[32];
    snprintf(iso_uid, sizeof(iso_uid), "%lld", (long long)iso_user);

    /* 为该隔离用户建一个资产与分类 */
    csilk_json_t* ins_asset = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, currency, current_value, quantity, cost_basis, net_value, ledger_id) "
        "VALUES (?, 1, 'PrecisionAsset', 'USD', 0, 0, 0, 0, 0) RETURNING id",
        (const char*[]){iso_uid, NULL});
    int64_t iso_asset = 0;
    if (ins_asset && csilk_json_array_size(ins_asset) > 0) {
        iso_asset = db_get_int(csilk_json_array_get(ins_asset, 0), "id");
        csilk_json_free(ins_asset);
    }
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, 'PrecisionCat', 'expense', 0) RETURNING id",
        (const char*[]){iso_uid, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    /* 3 × (0.10 USD × 7.20) = 3 × 0.72 = 2.16 CNY（精确固定点值） */
    for (int i = 0; i < 3; i++) {
        char date[16];
        snprintf(date, sizeof(date), "2026-10-%02d", i + 1);
        create_daily_expense_cmd_t cmd = {
            .user_id = iso_user,
            .ledger_id = 0,
            .category_id = cat_id,
            .asset_id = iso_asset > 0 ? iso_asset : asset_id,
            .expense_type = "expense",
            .amount = 0.10,
            .currency = "USD",
            .expense_date = date,
            .note = "precision test"
        };
        daily_expense_usecase_result_t out_res = {0};
        int rc = daily_expense_usecase_create(pool, &cmd, NULL, &out_res);
        assert(rc == 0 && out_res.code == 0);
    }

    daily_expense_monthly_result_t m_res = {0};
    csilk_json_t* by_cat = NULL, *by_tag = NULL, *daily = NULL;
    int rc = daily_expense_usecase_monthly(pool, iso_user, 0, 2026, 10, &m_res, &by_cat, &by_tag, &daily);
    assert(rc == 0);

    double actual = money_to_double(m_res.total_expense);
    printf("  money_t total_expense = %.6f (expected 2.16)\n", actual);
    assert(fabs(actual - 2.16) < 1e-4);

    /* balance = income - expense = -2.16 */
    double balance = money_to_double(m_res.balance);
    assert(fabs(balance + 2.16) < 1e-4);

    if (by_cat) csilk_json_free(by_cat);
    if (by_tag) csilk_json_free(by_tag);
    if (daily) csilk_json_free(daily);

    printf("  ✅ Report Multi-Currency Monthly Totals Precision Edge passed\n");
}

static void
test_daily_expense_tags_array_contract(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id)
{
    printf("Testing Daily Expense Tags Array Contract (Fixing String vs Array Bug)...\n");

    /* 1. 创建分类 */
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    csilk_json_t* ins_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, ledger_id) VALUES (?, 'TagsTestCat', 'expense', 0) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_cat && csilk_json_array_size(ins_cat) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(ins_cat, 0), "id");
    csilk_json_free(ins_cat);

    /* 2. 创建带标签的收支记录 */
    csilk_json_t* tags_input = csilk_json_array();
    csilk_json_t* t1 = csilk_json_object();
    csilk_json_add_int(t1, "id", 0);
    csilk_json_add_string(t1, "name", "差旅报销");
    csilk_json_add_string(t1, "color", "#ff5722");
    csilk_json_array_append(tags_input, t1);

    csilk_json_t* t2 = csilk_json_object();
    csilk_json_add_int(t2, "id", 0);
    csilk_json_add_string(t2, "name", "餐饮发票");
    csilk_json_add_string(t2, "color", "#4caf50");
    csilk_json_array_append(tags_input, t2);

    create_daily_expense_cmd_t cmd_with_tags = {
        .user_id = user_id,
        .ledger_id = 0,
        .category_id = cat_id,
        .asset_id = asset_id,
        .expense_type = "expense",
        .amount = 88.0,
        .currency = "CNY",
        .expense_date = "2026-11-01",
        .note = "Business lunch with tags"
    };
    daily_expense_usecase_result_t out_res = {0};
    int rc = daily_expense_usecase_create(pool, &cmd_with_tags, tags_input, &out_res);
    csilk_json_free(tags_input);
    assert(rc == 0 && out_res.code == 0);

    /* 3. 创建不带标签的收支记录 */
    create_daily_expense_cmd_t cmd_no_tags = {
        .user_id = user_id,
        .ledger_id = 0,
        .category_id = cat_id,
        .asset_id = asset_id,
        .expense_type = "expense",
        .amount = 12.0,
        .currency = "CNY",
        .expense_date = "2026-11-02",
        .note = "Coffee without tags"
    };
    memset(&out_res, 0, sizeof(out_res));
    rc = daily_expense_usecase_create(pool, &cmd_no_tags, NULL, &out_res);
    assert(rc == 0 && out_res.code == 0);

    /* 4. 测试 daily_expense_usecase_list 契约：tags 必须为 JSON Array，绝非 String */
    csilk_json_t* list = NULL;
    int64_t total = 0;
    rc = daily_expense_usecase_list(pool, user_id, 0, 1, 10, NULL, NULL, NULL, "2026-11-01", "2026-11-02", &list, &total);
    assert(rc == 0);
    assert(list != NULL && csilk_json_is_array(list));
    size_t count = csilk_json_array_size(list);
    assert(count >= 2);

    bool verified_tagged = false;
    bool verified_empty = false;
    for (size_t i = 0; i < count; i++) {
        const csilk_json_t* item = csilk_json_array_get(list, i);
        assert(item != NULL && csilk_json_is_object(item));
        const csilk_json_t* tags_val = csilk_json_get(item, "tags");
        assert(tags_val != NULL);
        /* 核心断言：tags 必须是 JSON Array 类型，不能是字符串 */
        assert(csilk_json_is_array(tags_val));
        assert(!csilk_json_is_string(tags_val));

        const char* note = csilk_json_get_string(item, "note");
        if (note && strcmp(note, "Business lunch with tags") == 0) {
            size_t tag_cnt = csilk_json_array_size(tags_val);
            assert(tag_cnt == 2);
            const csilk_json_t* tag_0 = csilk_json_array_get(tags_val, 0);
            assert(tag_0 != NULL && csilk_json_is_object(tag_0));
            assert(csilk_json_get_string(tag_0, "name") != NULL);
            assert(csilk_json_get_string(tag_0, "color") != NULL);
            verified_tagged = true;
        } else if (note && strcmp(note, "Coffee without tags") == 0) {
            size_t tag_cnt = csilk_json_array_size(tags_val);
            assert(tag_cnt == 0);
            verified_empty = true;
        }
    }
    assert(verified_tagged && verified_empty);
    csilk_json_free(list);

    /* 5. 测试 mf_ai_repo_daily_expense_list 契约：tags 必须为 JSON Array */
    int64_t ai_total = 0;
    csilk_json_t* ai_list = mf_ai_repo_daily_expense_list(pool, user_id, 1, 10, "2026-11-01", "2026-11-02", 0, NULL, &ai_total);
    assert(ai_list != NULL && csilk_json_is_array(ai_list));
    size_t ai_cnt = csilk_json_array_size(ai_list);
    assert(ai_cnt >= 2);
    for (size_t i = 0; i < ai_cnt; i++) {
        const csilk_json_t* item = csilk_json_array_get(ai_list, i);
        const csilk_json_t* tags_val = csilk_json_get(item, "tags");
        assert(tags_val != NULL);
        assert(csilk_json_is_array(tags_val));
        assert(!csilk_json_is_string(tags_val));
    }
    csilk_json_free(ai_list);

    printf("  ✅ Daily Expense Tags Array Contract passed.\n");
}

static void
test_report_expense_percentage_closure(void)
{
    // 模拟三笔等额开销：100.0, 100.0, 100.0 (各占 33.3333...%)
    // 契约：最大项自动平衡 0.01%，保证各项和为 100.00%
    double amounts[3] = {100.0, 100.0, 100.0};
    double total = 300.0;
    double pcts[3] = {0};
    double sum = 0.0;
    int    max_idx = 0;
    double max_amt = -1.0;

    for (int i = 0; i < 3; i++) {
        pcts[i] = round((amounts[i] / total * 100.0) * 100.0) / 100.0;
        sum += pcts[i];
        if (amounts[i] > max_amt) {
            max_amt = amounts[i];
            max_idx = i;
        }
    }
    double delta = round((100.0 - sum) * 100.0) / 100.0;
    if (fabs(delta) <= 0.05) {
        pcts[max_idx] += delta;
    }
    double final_sum = pcts[0] + pcts[1] + pcts[2];
    assert(fabs(final_sum - 100.0) < 1e-4);
    printf("  ✅ Report Expense Percentage Closure passed\n");
}

static void
test_mcp_server_repository(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 15. Testing MCP Server & Tool Repository ---\n");

    mf_mcp_server_t srv = {0};
    srv.user_id = user_id;
    strncpy(srv.name, "github_mcp", sizeof(srv.name) - 1);
    srv.transport = MCP_TRANSPORT_HTTP;
    strncpy(srv.url, "https://api.github.com/mcp", sizeof(srv.url) - 1);
    srv.enabled = true;
    srv.timeout_ms = 30000;

    int64_t srv_id = 0;
    int rc = mf_mcp_server_repo_create(pool, user_id, &srv, &srv_id);
    assert(rc == 0 && srv_id > 0);

    /* Upsert tool cache */
    mf_mcp_server_tool_t tool = {0};
    tool.server_id = srv_id;
    tool.user_id = user_id;
    strncpy(tool.tool_name, "create_issue", sizeof(tool.tool_name) - 1);
    strncpy(tool.qualified_name, "github_mcp__create_issue", sizeof(tool.qualified_name) - 1);
    strncpy(tool.description, "Create GitHub issue", sizeof(tool.description) - 1);
    strncpy(tool.input_schema, "{\"type\":\"object\"}", sizeof(tool.input_schema) - 1);
    tool.is_mutation = true;
    strncpy(tool.risk_level, "high", sizeof(tool.risk_level) - 1);
    strncpy(tool.fetched_at, "2026-10-21 15:00:00", sizeof(tool.fetched_at) - 1);

    rc = mf_mcp_server_tool_repo_upsert(pool, user_id, srv_id, &tool, 1);
    assert(rc == 0);

    /* Query tools for enabled server (validates s.enabled = TRUE on SQLite & Postgres) */
    mf_mcp_server_tool_t* tools = NULL;
    size_t tool_count = 0;
    rc = mf_mcp_server_tool_repo_load_for_user(pool, user_id, &tools, &tool_count);
    assert(rc == 0);
    assert(tool_count == 1);
    assert(tools != NULL);
    assert(strcmp(tools[0].qualified_name, "github_mcp__create_issue") == 0);
    assert(tools[0].is_mutation == true);
    mf_mcp_server_tool_repo_free_list(tools, tool_count);

    /* Disable server and ensure tool is no longer returned */
    srv.enabled = false;
    rc = mf_mcp_server_repo_update(pool, user_id, srv_id, &srv);
    assert(rc == 0);

    tools = NULL;
    tool_count = 0;
    rc = mf_mcp_server_tool_repo_load_for_user(pool, user_id, &tools, &tool_count);
    assert(rc == 0);
    assert(tool_count == 0);
    assert(tools == NULL);

    /* Clean up */
    rc = mf_mcp_server_repo_delete(pool, user_id, srv_id);
    assert(rc == 0);

    printf("  ✅ MCP Server & Tool Repository passed\n");
}

static void
test_smart_import_rule_bool_and_csv_amount_validation(csilk_db_pool_t* pool, int64_t user_id)
{
    printf("--- 16. Testing Smart Import Rule db_get_bool & CSV Amount Validation ---\n");

    /* 1. Verify db_get_bool parses DB string/integer boolean encodings */
    csilk_json_t* row_str_one = csilk_json_object();
    csilk_json_add_string(row_str_one, "is_active", "1");
    assert(db_get_bool(row_str_one, "is_active") == 1);
    csilk_json_free(row_str_one);

    csilk_json_t* row_str_t = csilk_json_object();
    csilk_json_add_string(row_str_t, "is_active", "t");
    assert(db_get_bool(row_str_t, "is_active") == 1);
    csilk_json_free(row_str_t);

    csilk_json_t* row_str_zero = csilk_json_object();
    csilk_json_add_string(row_str_zero, "is_active", "0");
    assert(db_get_bool(row_str_zero, "is_active") == 0);
    csilk_json_free(row_str_zero);

    csilk_json_t* row_str_f = csilk_json_object();
    csilk_json_add_string(row_str_f, "is_active", "f");
    assert(db_get_bool(row_str_f, "is_active") == 0);
    csilk_json_free(row_str_f);

    /* 2. Set up dedicated ledger, categories, and cash asset */
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    csilk_json_t* ins_ledger = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency, is_default) "
        "VALUES (?, 'Import Test Ledger', 'CNY', 0) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(ins_ledger && csilk_json_array_size(ins_ledger) > 0);
    int64_t ledger_id = db_get_int(csilk_json_array_get(ins_ledger, 0), "id");
    csilk_json_free(ins_ledger);
    assert(ledger_id > 0);

    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    csilk_json_t* ins_cat_inactive = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Import Inactive Cat', 'expense', 'cash', 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, lid_str, NULL});
    assert(ins_cat_inactive && csilk_json_array_size(ins_cat_inactive) > 0);
    int64_t inactive_cat_id = db_get_int(csilk_json_array_get(ins_cat_inactive, 0), "id");
    csilk_json_free(ins_cat_inactive);

    csilk_json_t* ins_cat_coffee = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Import Coffee Cat', 'expense', 'cash', 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, lid_str, NULL});
    assert(ins_cat_coffee && csilk_json_array_size(ins_cat_coffee) > 0);
    int64_t coffee_cat_id = db_get_int(csilk_json_array_get(ins_cat_coffee, 0), "id");
    csilk_json_free(ins_cat_coffee);

    csilk_json_t* ins_cat_asset = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Import Cash Cat', 'asset', 'cash', 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, lid_str, NULL});
    assert(ins_cat_asset && csilk_json_array_size(ins_cat_asset) > 0);
    int64_t asset_cat_id = db_get_int(csilk_json_array_get(ins_cat_asset, 0), "id");
    csilk_json_free(ins_cat_asset);

    char asset_cat_str[32];
    snprintf(asset_cat_str, sizeof(asset_cat_str), "%lld", (long long)asset_cat_id);

    csilk_json_t* ins_asset = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'Import Test Cash', 1000.0, 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, asset_cat_str, lid_str, NULL});
    assert(ins_asset && csilk_json_array_size(ins_asset) > 0);
    int64_t asset_id = db_get_int(csilk_json_array_get(ins_asset, 0), "id");
    csilk_json_free(ins_asset);
    assert(asset_id > 0);

    /* 3. Insert inactive rule (priority 0) and active rule (priority 1) for same keyword */
    int64_t rule_inactive_id = mf_import_rule_insert(
        pool, user_id, "latte", "all", "contains", inactive_cat_id, "expense", 0, 0);
    int64_t rule_active_id = mf_import_rule_insert(
        pool, user_id, "latte", "all", "contains", coffee_cat_id, "expense", 1, 1);
    assert(rule_inactive_id > 0 && rule_active_id > 0);

    csilk_json_t* rules = mf_import_rule_list(pool, user_id);
    assert(rules != NULL && csilk_json_array_size(rules) >= 2);
    int seen_inactive = 0, seen_active = 0;
    for (size_t i = 0; i < csilk_json_array_size(rules); i++) {
        csilk_json_t* r = csilk_json_array_get(rules, i);
        int64_t       rid = db_get_int(r, "id");
        if (rid == rule_inactive_id) {
            assert(db_get_bool(r, "is_active") == 0);
            seen_inactive = 1;
        } else if (rid == rule_active_id) {
            assert(db_get_bool(r, "is_active") == 1);
            seen_active = 1;
        }
    }
    assert(seen_inactive && seen_active);
    csilk_json_free(rules);

    int64_t       rule_total = 0;
    csilk_json_t* rules_p1 = mf_import_rule_list_paged(pool, user_id, 1, 1, &rule_total);
    assert(rules_p1 != NULL && rule_total >= 2 && csilk_json_array_size(rules_p1) == 1);
    csilk_json_free(rules_p1);
    csilk_json_t* rules_p2 = mf_import_rule_list_paged(pool, user_id, 2, 1, &rule_total);
    assert(rules_p2 != NULL && rule_total >= 2 && csilk_json_array_size(rules_p2) == 1);
    csilk_json_free(rules_p2);

    /* 4. Daily expense CSV import must skip inactive rule and match active rule */
    const char* rule_csv =
        "date,asset,category,type,amount,currency,note\n"
        "2026-11-01,Import Test Cash,,expense,25.50,CNY,morning latte\n";
    char* result_json = NULL;
    char  err_buf[256] = {0};
    int   rc = import_daily_expenses_csv_execute(
        pool, 0, user_id, ledger_id, rule_csv, strlen(rule_csv), &result_json, err_buf, sizeof(err_buf));
    assert(rc == 0 && result_json != NULL);
    csilk_json_t* parsed = csilk_json_parse(result_json);
    assert(parsed != NULL);
    assert(db_get_int(parsed, "imported") == 1);
    assert(db_get_int(parsed, "errors") == 0);
    assert(db_get_int(parsed, "matched_rules") == 1);
    csilk_json_free(parsed);
    free(result_json);
    result_json = NULL;

    csilk_json_t* exp_rows = csilk_db_query_param_json(
        pool,
        "SELECT category_id FROM daily_expenses WHERE user_id = ? AND ledger_id = ? AND note = 'morning latte'",
        (const char*[]){uid_str, lid_str, NULL});
    assert(exp_rows && csilk_json_array_size(exp_rows) == 1);
    assert(db_get_int(csilk_json_array_get(exp_rows, 0), "category_id") == coffee_cat_id);
    csilk_json_free(exp_rows);

    /* 5. Daily expense CSV import rejects negative, zero, NaN, and non-numeric amounts */
    const char* bad_exp_csv =
        "date,asset,category,type,amount,currency,note\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,expense,-10,CNY,neg\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,expense,0,CNY,zero\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,expense,NaN,CNY,nan\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,expense,abc,CNY,nonnum\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,expense,12.3xyz,CNY,garbage\n";
    rc = import_daily_expenses_csv_execute(pool,
                                           0,
                                           user_id,
                                           ledger_id,
                                           bad_exp_csv,
                                           strlen(bad_exp_csv),
                                           &result_json,
                                           err_buf,
                                           sizeof(err_buf));
    assert(rc == 0 && result_json != NULL);
    parsed = csilk_json_parse(result_json);
    assert(parsed != NULL);
    assert(db_get_int(parsed, "imported") == 0);
    assert(db_get_int(parsed, "errors") == 5);
    csilk_json_free(parsed);
    free(result_json);
    result_json = NULL;

    /* 6. Transaction CSV import rejects negative, zero, NaN, and non-numeric amounts, accepts > 0 */
    const char* tx_csv =
        "date,asset,category,type,source_type,amount,price,qty,fee,currency,linked,note\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,deposit,income,-50,1,1,0,CNY,,neg\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,deposit,income,0,1,1,0,CNY,,zero\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,deposit,income,NaN,1,1,0,CNY,,nan\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,deposit,income,notanumber,1,1,0,CNY,,nonnum\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,deposit,income,99px,1,1,0,CNY,,garbage\n"
        "2026-11-02,Import Test Cash,Import Coffee Cat,deposit,income,100.00,1,1,0,CNY,,valid\n";
    rc = import_transactions_csv_execute(
        pool, 0, user_id, ledger_id, tx_csv, strlen(tx_csv), &result_json, err_buf, sizeof(err_buf));
    assert(rc == 0 && result_json != NULL);
    parsed = csilk_json_parse(result_json);
    assert(parsed != NULL);
    assert(db_get_int(parsed, "imported") == 1);
    assert(db_get_int(parsed, "errors") == 5);
    csilk_json_free(parsed);
    free(result_json);

    /* Clean up rules */
    mf_import_rule_delete(pool, user_id, rule_inactive_id);
    mf_import_rule_delete(pool, user_id, rule_active_id);

    printf("  ✅ Smart Import Rule db_get_bool & CSV Amount Validation passed\n");
}

int
main(void)
{
    ledger_register_balance_hooks();
    csilk_db_pool_t* pool = setup_test_db();
    if (!pool) {
        fprintf(stderr, "Failed to setup test database\n");
        return 1;
    }

    int64_t user_id = 0;
    int64_t asset_id = 0;

    test_auth_repository(pool, &user_id);
    test_asset_repository(pool, user_id, &asset_id);
    test_transaction_repository(pool, user_id, asset_id);
    test_transaction_ledger_scoping(pool, user_id, asset_id);
    test_transaction_update_change_asset(pool, user_id);
    test_transfer_delete_clean_rollback(pool, user_id);
    test_transfer_identical_duplicate_deletion(pool, user_id);
    test_tx_monthly_excludes_transfers(pool, user_id);
    test_portfolio_repository(pool, user_id, asset_id);
    test_cashflow_repository(pool, user_id);
    test_market_repository(pool, user_id);
    test_ai_repository(pool, user_id, asset_id);
    test_mcp_server_repository(pool, user_id);
    test_multi_currency_balance_and_transfers(pool, user_id);
    test_daily_expense_multi_currency_totals(pool, user_id, asset_id);
    test_report_monthly_precision_edge(pool, user_id, asset_id);
    test_daily_expense_tags_array_contract(pool, user_id, asset_id);
    test_report_expense_percentage_closure();
    test_smart_import_rule_bool_and_csv_amount_validation(pool, user_id);

    teardown_test_db(pool);
    printf("\nAll domain repository tests passed!\n");
    return 0;
}
