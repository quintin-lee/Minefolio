#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "application/category/usecases.h"
#include "application/ledger/usecases.h"
#include "application/portfolio/commands.h"
#include "application/portfolio/usecases.h"
#include "common/db.h"
#include "core/financial/rebalance.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "test_db_setup.h"
#include "csilk/csilk.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
assert_near(double actual, double expected, double tol, const char* label)
{
    if (fabs(actual - expected) > tol) {
        fprintf(stderr,
                "FAIL %s: actual=%.6f expected=%.6f (tol=%.6f)\n",
                label,
                actual,
                expected,
                tol);
        assert(fabs(actual - expected) <= tol);
    }
}

static void
test_classifications(void)
{
    char key[64] = {0};

    assert(mf_rebalance_is_valid_dimension("asset_class") == true);
    assert(mf_rebalance_is_valid_dimension("currency") == true);
    assert(mf_rebalance_is_valid_dimension("market") == true);
    assert(mf_rebalance_is_valid_dimension("unknown") == false);

    mf_rebalance_classify_asset_class("stock", key, sizeof(key));
    assert(strcmp(key, "stock") == 0);
    mf_rebalance_classify_asset_class("money_market", key, sizeof(key));
    assert(strcmp(key, "cash") == 0);
    mf_rebalance_classify_asset_class("gold", key, sizeof(key));
    assert(strcmp(key, "commodity") == 0);
    mf_rebalance_classify_asset_class("weird_custom", key, sizeof(key));
    assert(strcmp(key, "other") == 0);

    mf_rebalance_classify_market("600519.SS", "stock", "CNY", key, sizeof(key));
    assert(strcmp(key, "cn") == 0);
    mf_rebalance_classify_market("00700.HK", "stock", "HKD", key, sizeof(key));
    assert(strcmp(key, "hk") == 0);
    mf_rebalance_classify_market("AAPL", "stock", "USD", key, sizeof(key));
    assert(strcmp(key, "us") == 0);
    mf_rebalance_classify_market("BTC-USD", "crypto", "USD", key, sizeof(key));
    assert(strcmp(key, "crypto") == 0);
    mf_rebalance_classify_market("", "gold", "CNY", key, sizeof(key));
    assert(strcmp(key, "commodity") == 0);
    printf("  ✓ Rebalance bucket classifications passed.\n");
}

static void
test_pure_rebalance_math(void)
{
    /* Zero additional cash: Stock 70k (70%), Bond 20k (20%), Cash 10k (10%) -> Target 50/30/20 */
    mf_rebalance_bucket_input_t inputs[3] = {
        {.bucket_key = "stock", .current_value = 70000.0, .target_weight_pct = 50.0, .asset_count = 2},
        {.bucket_key = "bond", .current_value = 20000.0, .target_weight_pct = 30.0, .asset_count = 1},
        {.bucket_key = "cash", .current_value = 10000.0, .target_weight_pct = 20.0, .asset_count = 1},
    };
    mf_rebalance_bucket_result_t out[3];
    mf_rebalance_summary_t       sum = {0};

    assert(mf_rebalance_compute("asset_class", inputs, 3, 0.0, 5.0, out, &sum) == 0);
    assert(sum.has_targets == true);
    assert_near(sum.total_value, 100000.0, 1e-4, "total_value");
    assert_near(sum.max_abs_drift_pct, 20.0, 1e-4, "max_abs_drift_pct");
    assert(sum.needs_rebalance_count == 3);
    assert_near(sum.total_sell_amount, 20000.0, 1e-4, "total_sell");
    assert_near(sum.total_buy_amount, 20000.0, 1e-4, "total_buy");
    assert_near(sum.turnover_amount, 20000.0, 1e-4, "turnover");
    assert(strcmp(out[0].action, "sell") == 0);
    assert_near(out[0].delta_amount, -20000.0, 1e-4, "sell stock 20k");
    assert(strcmp(out[1].action, "buy") == 0);
    assert_near(out[1].delta_amount, 10000.0, 1e-4, "buy bond 10k");

    /* Drift inside threshold (4% < 5%) with no extra cash -> hold */
    mf_rebalance_bucket_input_t hold_in[2] = {
        {.bucket_key = "stock", .current_value = 54000.0, .target_weight_pct = 50.0},
        {.bucket_key = "bond", .current_value = 46000.0, .target_weight_pct = 50.0},
    };
    assert(mf_rebalance_compute("asset_class", hold_in, 2, 0.0, 5.0, out, &sum) == 0);
    assert(sum.needs_rebalance_count == 0);
    assert(strcmp(out[0].action, "hold") == 0);
    assert(strcmp(out[1].action, "hold") == 0);

    /* Additional cash +10k -> projected 110k -> 55k / 55k -> stock +1k, bond +9k both buy */
    assert(mf_rebalance_compute("asset_class", hold_in, 2, 10000.0, 5.0, out, &sum) == 0);
    assert_near(sum.projected_total_value, 110000.0, 1e-4, "projected with cash");
    assert(sum.needs_rebalance_count == 2);
    assert(strcmp(out[0].action, "buy") == 0);
    assert_near(out[0].delta_amount, 1000.0, 1e-4, "stock +1k");
    assert_near(out[1].delta_amount, 9000.0, 1e-4, "bond +9k");

    /* No targets set */
    mf_rebalance_bucket_input_t notgt[1] = {{.bucket_key = "stock", .current_value = 10000.0}};
    assert(mf_rebalance_compute("asset_class", notgt, 1, 0.0, 5.0, out, &sum) == 0);
    assert(sum.has_targets == false);
    assert(strcmp(out[0].action, "hold") == 0);
    assert(sum.needs_rebalance_count == 0);
    printf("  ✓ Pure rebalance math & drift threshold tests passed.\n");
}

static void
test_e2e_rebalance_usecases(csilk_db_pool_t* pool)
{
    int64_t uid = 0;
    assert(mf_auth_repo_create(pool, "rebalance_user", "hash_pw_123456", &uid) == 0);
    ledger_usecase_result_t lres = {0};
    create_ledger_cmd_t     lcmd = {.user_id = uid, .name = "Main", .currency = "CNY"};
    int64_t                 lid  = ledger_usecase_create(pool, &lcmd, &lres);
    assert(lid > 0);
    account_usecase_seed_default(pool, uid, lid);
    int64_t acc_id = account_find_default(pool, uid, lid);
    assert(acc_id > 0);

    category_usecase_result_t cres    = {0};
    int64_t                   cat_cash = 0, cat_stk = 0;
    create_category_cmd_t     c1 = {.user_id = uid,
                                    .ledger_id = lid,
                                    .name = "Cash",
                                    .type = "asset",
                                    .asset_type = "cash",
                                    .currency = "CNY"};
    assert(category_usecase_create(pool, &c1, &cat_cash, &cres) == 0);
    create_category_cmd_t c2 = {.user_id = uid,
                                .ledger_id = lid,
                                .name = "Stock",
                                .type = "asset",
                                .asset_type = "stock",
                                .currency = "CNY"};
    assert(category_usecase_create(pool, &c2, &cat_stk, &cres) == 0);

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t     a1   = {.user_id = uid,
                                   .ledger_id = lid,
                                   .account_id = acc_id,
                                   .category_id = cat_stk,
                                   .name = "Moutai",
                                   .symbol = "600519.SS",
                                   .current_value_str = "80000.00",
                                   .currency = "CNY"};
    assert(asset_usecase_create(pool, &a1, &ares) == 0);

    create_asset_cmd_t a2 = {.user_id = uid,
                             .ledger_id = lid,
                             .account_id = acc_id,
                             .category_id = cat_cash,
                             .name = "Wallet",
                             .current_value_str = "20000.00",
                             .currency = "CNY"};
    assert(asset_usecase_create(pool, &a2, &ares) == 0);

    /* Reject invalid sum != 100 */
    mf_target_allocation_entry_t bad_items[2] = {
        {.bucket_key = "stock", .target_weight_pct = 50.0},
        {.bucket_key = "cash", .target_weight_pct = 20.0},
    };
    save_target_allocations_cmd_t bad_save = {
        .user_id = uid, .ledger_id = lid, .dimension = "asset_class", .items = bad_items, .item_count = 2};
    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res  = {0};
    assert(portfolio_usecase_save_target_allocations(pool, &bad_save, &resp, &res) < 0);
    assert(res.code == 400);

    /* Reject invalid dimension */
    save_target_allocations_cmd_t bad_dim = {
        .user_id = uid, .ledger_id = lid, .dimension = "sector", .items = bad_items, .item_count = 2};
    assert(portfolio_usecase_save_target_allocations(pool, &bad_dim, &resp, &res) < 0);
    assert(res.code == 400);

    /* Save valid 50% stock, 30% bond (target-only zero holding), 20% cash */
    mf_target_allocation_entry_t ok_items[3] = {
        {.bucket_key = "stock", .target_weight_pct = 50.0},
        {.bucket_key = "bond", .target_weight_pct = 30.0},
        {.bucket_key = "cash", .target_weight_pct = 20.0},
    };
    save_target_allocations_cmd_t ok_save = {
        .user_id = uid, .ledger_id = lid, .dimension = "asset_class", .items = ok_items, .item_count = 3};
    assert(portfolio_usecase_save_target_allocations(pool, &ok_save, &resp, &res) == 0);
    assert(resp && db_get_int(resp, "saved_count") == 3);
    csilk_json_free(resp);

    query_portfolio_rebalance_cmd_t qcmd = {
        .user_id             = uid,
        .ledger_id           = lid,
        .dimension           = "asset_class",
        .base_currency       = "CNY",
        .drift_threshold_pct = 5.0,
        .additional_cash     = 0.0,
    };
    resp = NULL;
    assert(portfolio_usecase_get_rebalance(pool, &qcmd, &resp, &res) == 0);
    assert(resp && csilk_json_get_bool(resp, "has_data") == true);
    csilk_json_t* sum     = csilk_json_get_object(resp, "summary");
    csilk_json_t* buckets = csilk_json_get_array(resp, "buckets");
    assert(sum && buckets && csilk_json_array_size(buckets) == 3);
    assert(csilk_json_get_bool(sum, "has_targets") == true);
    assert_near(db_get_num(sum, "total_value"), 100000.0, 0.1, "E2E total_value");
    assert_near(db_get_num(sum, "max_abs_drift_pct"), 30.0, 0.1, "E2E max drift 30%");
    assert_near(db_get_num(sum, "total_sell_amount"), 30000.0, 0.1, "E2E sell 30k");
    assert_near(db_get_num(sum, "total_buy_amount"), 30000.0, 0.1, "E2E buy 30k");
    csilk_json_free(resp);

    /* Clear target allocations */
    save_target_allocations_cmd_t clr = {
        .user_id = uid, .ledger_id = lid, .dimension = "asset_class", .items = NULL, .item_count = 0};
    resp = NULL;
    assert(portfolio_usecase_save_target_allocations(pool, &clr, &resp, &res) == 0);
    assert(resp && db_get_int(resp, "saved_count") == 0);
    csilk_json_free(resp);

    resp = NULL;
    assert(portfolio_usecase_get_rebalance(pool, &qcmd, &resp, &res) == 0);
    assert(csilk_json_get_bool(csilk_json_get_object(resp, "summary"), "has_targets") == false);
    csilk_json_free(resp);

    /* Also check market dimension classification */
    qcmd.dimension = "market";
    resp           = NULL;
    assert(portfolio_usecase_get_rebalance(pool, &qcmd, &resp, &res) == 0);
    csilk_json_t* mb = csilk_json_get_array(resp, "buckets");
    assert(mb && csilk_json_array_size(mb) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(mb, 0), "bucket_key"), "cn") == 0);
    csilk_json_free(resp);

    /* Verify ledger_id == 0 path (3 SQL bind params: a.user_id + MF_RBAC_ASSET_UNMASKED_SQL) */
    query_portfolio_rebalance_cmd_t all_l_cmd = qcmd;
    all_l_cmd.ledger_id                       = 0;
    all_l_cmd.dimension                       = "asset_class";
    resp                                      = NULL;
    assert(portfolio_usecase_get_rebalance(pool, &all_l_cmd, &resp, &res) == 0);
    assert(resp && csilk_json_get_bool(resp, "has_data") == true);
    assert_near(db_get_num(csilk_json_get_object(resp, "summary"), "total_value"),
                100000.0,
                0.1,
                "E2E ledger_id=0 total_value");
    csilk_json_free(resp);

    /* Verify MF_RBAC_ASSET_UNMASKED_SQL excludes masked accounts for non-owner viewer */
    int64_t member_uid = 0;
    assert(mf_auth_repo_create(pool, "rebalance_member", "hash_pw_123456", &member_uid) == 0);
    char s_lid[32], s_mid[32];
    snprintf(s_lid, sizeof(s_lid), "%lld", (long long)lid);
    snprintf(s_mid, sizeof(s_mid), "%lld", (long long)member_uid);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'viewer')",
               (const char*[]){s_lid, s_mid, NULL}) >= 0);
    account_usecase_result_t acres = {0};
    assert(account_permission_usecase_set(
               pool, uid, lid, acc_id, member_uid, "viewer", 1, 0, &acres) == 0);

    query_portfolio_rebalance_cmd_t mem_cmd = qcmd;
    mem_cmd.user_id                         = member_uid;
    mem_cmd.dimension                       = "asset_class";
    resp                                    = NULL;
    assert(portfolio_usecase_get_rebalance(pool, &mem_cmd, &resp, &res) == 0);
    assert(resp && csilk_json_get_bool(resp, "has_data") == false);
    assert_near(db_get_num(csilk_json_get_object(resp, "summary"), "total_value"),
                0.0,
                0.001,
                "E2E masked member total_value");
    csilk_json_free(resp);

    printf("  ✓ E2E SQLite target allocation persistence & rebalance tests passed.\n");
}

int
main(void)
{
    printf("=== Running Unit Test: Portfolio Rebalance ===\n");
    test_classifications();
    test_pure_rebalance_math();

    const char* db_file = "/tmp/test_portfolio_rebalance.db";
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_file, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_portfolio_rebalance_jwt_32b", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_file);
    assert(pool != NULL);
    test_e2e_rebalance_usecases(pool);

    printf("All portfolio rebalance tests passed!\n");
    return 0;
}
