#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "application/category/usecases.h"
#include "application/ledger/usecases.h"
#include "application/transaction/usecases.h"
#include "application/transfer/usecases.h"
#include "services/report_asset_service.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/financial/decimal.h"
#include "core/ledger/ledger_engine.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "test_db_setup.h"
#include "csilk/csilk.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
create_user_with_ledger_and_cats(csilk_db_pool_t* pool,
                                 const char*      username,
                                 int64_t*         out_user_id,
                                 int64_t*         out_ledger_id,
                                 int64_t*         out_account_id,
                                 int64_t*         out_cash_cat_id,
                                 int64_t*         out_stock_cat_id)
{
    int rc = mf_auth_repo_create(pool, username, "hash_pw_123456", out_user_id);
    assert(rc == 0 && *out_user_id > 0);

    ledger_usecase_result_t lres = {0};
    create_ledger_cmd_t     lcmd = {
            .user_id = *out_user_id,
            .name = "默认账本",
            .currency = "CNY",
    };
    *out_ledger_id = ledger_usecase_create(pool, &lcmd, &lres);
    assert(*out_ledger_id > 0 && lres.code == 0);

    account_usecase_seed_default(pool, *out_user_id, *out_ledger_id);
    *out_account_id = account_find_default(pool, *out_user_id, *out_ledger_id);
    assert(*out_account_id > 0);

    category_usecase_result_t cres = {0};
    create_category_cmd_t     cash_cmd = {
            .user_id = *out_user_id,
            .ledger_id = *out_ledger_id,
            .name = "现金测试",
            .type = "asset",
            .asset_type = "cash",
            .currency = "CNY",
    };
    rc = category_usecase_create(pool, &cash_cmd, out_cash_cat_id, &cres);
    assert(rc == 0 && *out_cash_cat_id > 0);

    create_category_cmd_t stock_cmd = {
        .user_id = *out_user_id,
        .ledger_id = *out_ledger_id,
        .name = "股票测试",
        .type = "asset",
        .asset_type = "stock",
        .currency = "CNY",
    };
    rc = category_usecase_create(pool, &stock_cmd, out_stock_cat_id, &cres);
    assert(rc == 0 && *out_stock_cat_id > 0);
}

static int64_t
create_asset(csilk_db_pool_t* pool,
             int64_t          user_id,
             int64_t          ledger_id,
             int64_t          account_id,
             int64_t          category_id,
             const char*      name,
             const char*      initial_val_str)
{
    asset_usecase_result_t ares = {0};
    create_asset_cmd_t     cmd = {
            .user_id = user_id,
            .ledger_id = ledger_id,
            .account_id = account_id,
            .category_id = category_id,
            .name = name,
            .current_value_str = initial_val_str,
            .currency = "CNY",
    };
    int rc = asset_usecase_create(pool, &cmd, &ares);
    assert(rc == 0 && ares.code == 0 && ares.id > 0);
    return ares.id;
}

static void
assert_asset_value(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, double expected)
{
    csilk_json_t* rows = asset_get_raw(pool, user_id, asset_id);
    assert(rows != NULL && csilk_json_array_size(rows) == 1);
    csilk_json_t* row = csilk_json_array_get(rows, 0);
    double        actual = db_get_num(row, "current_value");
    assert(fabs(actual - expected) < 0.0001);
    csilk_json_free(rows);
}

static void
assert_asset_position(
    csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, double exp_qty, double exp_cost)
{
    csilk_json_t* rows = asset_get_raw(pool, user_id, asset_id);
    assert(rows != NULL && csilk_json_array_size(rows) == 1);
    csilk_json_t* row = csilk_json_array_get(rows, 0);
    assert(fabs(db_get_num(row, "quantity") - exp_qty) < 0.0001);
    assert(fabs(db_get_num(row, "cost_basis") - exp_cost) < 0.0001);
    csilk_json_free(rows);
}

static void
test_tx_validation_and_buy_fee_rollback(csilk_db_pool_t* pool,
                                         int64_t          user_id,
                                         int64_t          other_user_id,
                                         int64_t          ledger_id,
                                         int64_t          cash_id,
                                         int64_t          stock_id)
{
    tx_usecase_result_t res = {0};

    create_tx_cmd_t bad_user = {.user_id = 0, .type = "buy"};
    assert(tx_usecase_create(pool, &bad_user, &res) != 0 && res.code == 1002);

    create_tx_cmd_t bad_type = {.user_id = user_id, .type = "nonexistent_type"};
    assert(tx_usecase_create(pool, &bad_type, &res) != 0 && res.code == 1002);

    create_tx_cmd_t bad_source = {
        .user_id = user_id, .type = "buy", .source_type = "invalid_source"};
    assert(tx_usecase_create(pool, &bad_source, &res) != 0 && res.code == 1002);

    create_tx_cmd_t cross_user = {
        .user_id = other_user_id,
        .ledger_id = ledger_id,
        .asset_id = stock_id,
        .type = "buy",
        .amount_str = "100.00",
        .price_str = "10.00",
        .quantity_str = "10",
        .date = "2026-11-01",
    };
    assert(tx_usecase_create(pool, &cross_user, &res) != 0 && res.code != 0);

    // Valid buy with fee: 100 shares @ 10.00 = 1000.00, fee = 5.50 -> cash -1005.50
    create_tx_cmd_t buy_cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .asset_id = stock_id,
        .linked_asset_id = cash_id,
        .type = "buy",
        .amount_str = "1000.00",
        .price_str = "10.00",
        .quantity_str = "100",
        .fee_str = "5.50",
        .currency = "CNY",
        .date = "2026-11-01",
        .note = "buy etf",
        .idempotency_key = "idem-buy-001",
    };
    assert(tx_usecase_create(pool, &buy_cmd, &res) == 0 && res.code == 0 && res.created_id > 0);
    int64_t buy_tx_id = res.created_id;

    assert_asset_value(pool, user_id, cash_id, 8994.50);
    assert_asset_position(pool, user_id, stock_id, 100.0, 1005.50);

    // Fee child row exists
    csilk_json_t* fees = tx_child_fee_rows(pool, user_id, buy_tx_id);
    assert(fees != NULL && csilk_json_array_size(fees) == 1);
    csilk_json_free(fees);

    // Idempotency key replay returns the same ID without double debiting
    tx_usecase_result_t replay_res = {0};
    assert(tx_usecase_create(pool, &buy_cmd, &replay_res) == 0 && replay_res.code == 0);
    assert(replay_res.created_id == buy_tx_id);
    assert_asset_value(pool, user_id, cash_id, 8994.50);

    // Cross-user delete must fail without mutating state
    delete_tx_cmd_t bad_del = {.user_id = other_user_id, .tx_id = buy_tx_id};
    assert(tx_usecase_delete(pool, &bad_del, &res) != 0 && res.code != 0);
    assert_asset_value(pool, user_id, cash_id, 8994.50);

    // Owner delete rolls back fee child, funding cash, and stock position
    delete_tx_cmd_t del_cmd = {.user_id = user_id, .tx_id = buy_tx_id};
    assert(tx_usecase_delete(pool, &del_cmd, &res) == 0 && res.code == 0);

    fees = tx_child_fee_rows(pool, user_id, buy_tx_id);
    assert(fees == NULL || csilk_json_array_size(fees) == 0);
    if (fees) csilk_json_free(fees);

    assert_asset_value(pool, user_id, cash_id, 10000.00);
    assert_asset_position(pool, user_id, stock_id, 0.0, 0.0);
    printf("  [OK] tx validation, idempotency, fee child rollback passed\n");
}

static void
test_transfer_create_and_paired_delete(csilk_db_pool_t* pool,
                                       int64_t          user_id,
                                       int64_t          other_user_id,
                                       int64_t          ledger_id,
                                       int64_t          cash_a,
                                       int64_t          cash_b)
{
    transfer_usecase_result_t tres = {0};

    // Same asset transfer rejected
    create_transfer_cmd_t same_cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .from_asset_id = cash_a,
        .to_asset_id = cash_a,
        .amount_str = "50.00",
        .currency = "CNY",
        .transfer_date = "2026-11-02",
    };
    assert(transfer_usecase_create(pool, &same_cmd, &tres) != 0 && tres.code == 1002);

    // Cross-user asset rejected
    create_transfer_cmd_t xuser_cmd = {
        .user_id = other_user_id,
        .ledger_id = ledger_id,
        .from_asset_id = cash_a,
        .to_asset_id = cash_b,
        .amount_str = "50.00",
        .currency = "CNY",
        .transfer_date = "2026-11-02",
    };
    assert(transfer_usecase_create(pool, &xuser_cmd, &tres) != 0 && tres.code == 1003);

    // Valid transfer: 250.25 from cash_a (10000.00) -> cash_b (500.00)
    create_transfer_cmd_t ok_cmd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .from_asset_id = cash_a,
        .to_asset_id = cash_b,
        .amount_str = "250.25",
        .currency = "CNY",
        .transfer_date = "2026-11-02",
        .note = "move cash",
    };
    assert(transfer_usecase_create(pool, &ok_cmd, &tres) == 0 && tres.code == 0 && tres.id > 0);
    assert_asset_value(pool, user_id, cash_a, 9749.75);
    assert_asset_value(pool, user_id, cash_b, 750.25);

    // Deleting transfer_out deletes paired transfer_in and restores both balances
    int64_t       out_total = 0;
    csilk_json_t* out_rows =
        tx_list(pool, user_id, ledger_id, 1, 10, NULL, NULL, "transfer_out", NULL, NULL, NULL, &out_total);
    assert(out_rows != NULL && out_total == 1 && csilk_json_array_size(out_rows) == 1);
    int64_t out_tx_id = db_get_int(csilk_json_array_get(out_rows, 0), "id");
    assert(out_tx_id > 0);
    csilk_json_free(out_rows);

    tx_usecase_result_t txres = {0};
    delete_tx_cmd_t     del_cmd = {.user_id = user_id, .tx_id = out_tx_id};
    assert(tx_usecase_delete(pool, &del_cmd, &txres) == 0 && txres.code == 0);
    assert_asset_value(pool, user_id, cash_a, 10000.00);
    assert_asset_value(pool, user_id, cash_b, 500.00);

    // Confirm both transfer_out and transfer_in rows are gone
    int64_t       total = 0;
    csilk_json_t* remaining = tx_list(
        pool, user_id, ledger_id, 1, 50, NULL, NULL, "transfer_in", NULL, NULL, NULL, &total);
    assert(total == 0 && (remaining == NULL || csilk_json_array_size(remaining) == 0));
    if (remaining) csilk_json_free(remaining);
    printf("  [OK] transfer create and paired delete rollback passed\n");
}

static void
test_tx_update_deposit(csilk_db_pool_t* pool, int64_t user_id, int64_t ledger_id, int64_t cash_b)
{
    tx_usecase_result_t res = {0};
    create_tx_cmd_t     dep = {
            .user_id = user_id,
            .ledger_id = ledger_id,
            .asset_id = cash_b,
            .type = "deposit",
            .amount_str = "100.00",
            .currency = "CNY",
            .date = "2026-11-03",
            .note = "initial deposit",
    };
    assert(tx_usecase_create(pool, &dep, &res) == 0 && res.created_id > 0);
    assert_asset_value(pool, user_id, cash_b, 600.00);

    update_tx_cmd_t upd = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .tx_id = res.created_id,
        .asset_id = cash_b,
        .has_asset_id = true,
        .type = "deposit",
        .amount_str = "350.00",
        .currency = "CNY",
        .date = "2026-11-03",
        .note = "updated deposit",
    };
    assert(tx_usecase_update(pool, &upd, &res) == 0 && res.code == 0);
    assert_asset_value(pool, user_id, cash_b, 850.00);

    delete_tx_cmd_t del = {.user_id = user_id, .tx_id = upd.tx_id};
    assert(tx_usecase_delete(pool, &del, &res) == 0 && res.code == 0);
    assert_asset_value(pool, user_id, cash_b, 500.00);
    printf("  [OK] tx_usecase_update deposit adjustment passed\n");
}

static void
test_buy_overdraft_guard_and_negative_balance_ratios(csilk_db_pool_t* pool,
                                                     int64_t          user_id,
                                                     int64_t          ledger_id,
                                                     int64_t          account_id,
                                                     int64_t          cash_cat_id,
                                                     int64_t          stock_cat_id)
{
    category_usecase_result_t cres = {0};
    int64_t                   cc_cat_id = 0;
    create_category_cmd_t     cc_cat_cmd = {
            .user_id = user_id,
            .ledger_id = ledger_id,
            .name = "信用卡透支测试",
            .type = "asset",
            .asset_type = "credit_card",
            .currency = "CNY",
    };
    assert(category_usecase_create(pool, &cc_cat_cmd, &cc_cat_id, &cres) == 0 && cc_cat_id > 0);

    int64_t bank_id = create_asset(pool, user_id, ledger_id, account_id, cash_cat_id, "银行卡", "9965.00");
    int64_t cc_id = create_asset(pool, user_id, ledger_id, account_id, cc_cat_id, "信用卡", "0.00");
    int64_t stock_id = create_asset(pool, user_id, ledger_id, account_id, stock_cat_id, "贵州茅台", "0.00");

    /* 1. 默认拦截透支买入 (9965 < 14500 + 5) */
    tx_usecase_result_t res = {0};
    create_tx_cmd_t     buy_over = {
            .user_id = user_id,
            .ledger_id = ledger_id,
            .asset_id = stock_id,
            .linked_asset_id = bank_id,
            .type = "buy",
            .amount_str = "14500.00",
            .price_str = "1450.00",
            .quantity_str = "10",
            .fee_str = "5.00",
            .currency = "CNY",
            .date = "2026-12-01",
            .note = "overdraft blocked",
    };
    assert(tx_usecase_create(pool, &buy_over, &res) != 0 && res.code == 1002);
    assert_asset_value(pool, user_id, bank_id, 9965.00);
    assert_asset_position(pool, user_id, stock_id, 0.0, 0.0);

    /* 2. 显式确认透支后放行 */
    buy_over.allow_overdraft = true;
    assert(tx_usecase_create(pool, &buy_over, &res) == 0 && res.code == 0 && res.created_id > 0);
    assert_asset_value(pool, user_id, bank_id, -4540.00);
    assert_asset_position(pool, user_id, stock_id, 10.0, 14505.00);

    /* 3. 负余额存在时，HHI / max_holding_weight / by_category.pct / portfolio_weight 均不超过 100% */
    report_query_t  rq = {.user_id = user_id, .ledger_id = ledger_id, .base_currency = "CNY"};
    report_result_t rres = {0};
    report_position_overview(pool, &rq, &rres);
    assert(rres.code == 0 && rres.data_payload != NULL);
    double hhi = csilk_json_get_number(rres.data_payload, "hhi");
    double max_w = csilk_json_get_number(rres.data_payload, "max_holding_weight");
    double net_worth = csilk_json_get_number(rres.data_payload, "net_worth");
    assert(fabs(hhi - 1.0) < 1e-4);
    assert(fabs(max_w - 1.0) < 1e-4);
    assert(fabs(net_worth - 9960.0) < 1e-2);
    csilk_json_t* by_cat = csilk_json_get(rres.data_payload, "by_category");
    assert(by_cat && csilk_json_is_array(by_cat));
    for (size_t i = 0; i < csilk_json_array_size(by_cat); i++) {
        double pct = csilk_json_get_number(csilk_json_array_get(by_cat, i), "pct");
        assert(pct >= 0.0 && pct <= 100.0001);
    }
    csilk_json_free(rres.data_payload);

    csilk_json_t* detail = NULL;
    assert(asset_usecase_get(pool, user_id, user_id, stock_id, &detail) == 0 && detail);
    double pw = csilk_json_get_number(detail, "portfolio_weight");
    assert(fabs(pw - 1.0) < 1e-4);
    csilk_json_free(detail);

    /* 4. 信用卡（负债账户）买入不触发透支拦截 */
    create_tx_cmd_t buy_cc = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .asset_id = stock_id,
        .linked_asset_id = cc_id,
        .type = "buy",
        .amount_str = "1000.00",
        .price_str = "100.00",
        .quantity_str = "10",
        .fee_str = "0.00",
        .currency = "CNY",
        .date = "2026-12-02",
        .note = "cc funded",
    };
    assert(tx_usecase_create(pool, &buy_cc, &res) == 0 && res.code == 0 && res.created_id > 0);
    assert_asset_value(pool, user_id, cc_id, 1000.00);

    /* 5. 更新交易增加金额导致余额不足时默认拦截并完整回滚原交易 */
    int64_t bank2_id = create_asset(pool, user_id, ledger_id, account_id, cash_cat_id, "储蓄卡", "1000.00");
    int64_t fund_id = create_asset(pool, user_id, ledger_id, account_id, stock_cat_id, "测试基金", "0.00");
    create_tx_cmd_t small_buy = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .asset_id = fund_id,
        .linked_asset_id = bank2_id,
        .type = "buy",
        .amount_str = "600.00",
        .price_str = "1.00",
        .quantity_str = "600",
        .fee_str = "0.00",
        .currency = "CNY",
        .date = "2026-12-03",
    };
    assert(tx_usecase_create(pool, &small_buy, &res) == 0 && res.created_id > 0);
    assert_asset_value(pool, user_id, bank2_id, 400.00);

    update_tx_cmd_t upd_over = {
        .user_id = user_id,
        .ledger_id = ledger_id,
        .tx_id = res.created_id,
        .asset_id = fund_id,
        .has_asset_id = true,
        .linked_asset_id = bank2_id,
        .has_linked_asset_id = true,
        .type = "buy",
        .amount_str = "1200.00",
        .price_str = "1.00",
        .quantity_str = "1200",
        .fee_str = "0.00",
        .currency = "CNY",
        .date = "2026-12-03",
    };
    assert(tx_usecase_update(pool, &upd_over, &res) != 0 && res.code == 1002);
    assert_asset_value(pool, user_id, bank2_id, 400.00);
    assert_asset_position(pool, user_id, fund_id, 600.0, 600.0);

    upd_over.allow_overdraft = true;
    assert(tx_usecase_update(pool, &upd_over, &res) == 0 && res.code == 0);
    assert_asset_value(pool, user_id, bank2_id, -200.00);
    assert_asset_position(pool, user_id, fund_id, 1200.0, 1200.0);

    printf("  [OK] buy overdraft guard and negative balance ratio bounds passed\n");
}

int
main(void)
{
    printf("=== Running Transaction & Transfer Usecase Unit Tests ===\n");
    ledger_register_balance_hooks();
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_tx_transfer_usecases_jwt_secret_32b", 1);

    csilk_db_pool_t* pool = mf_test_db_setup("/tmp/test_mf_tx_transfer_usecases.db");
    assert(pool != NULL);

    int64_t u1 = 0, l1 = 0, a1 = 0, cash_cat1 = 0, stock_cat1 = 0;
    create_user_with_ledger_and_cats(pool, "tx_user_1", &u1, &l1, &a1, &cash_cat1, &stock_cat1);

    int64_t u2 = 0, l2 = 0, a2 = 0, cash_cat2 = 0, stock_cat2 = 0;
    create_user_with_ledger_and_cats(pool, "tx_user_2", &u2, &l2, &a2, &cash_cat2, &stock_cat2);

    int64_t cash_a = create_asset(pool, u1, l1, a1, cash_cat1, "主现金账户", "10000.00");
    int64_t cash_b = create_asset(pool, u1, l1, a1, cash_cat1, "备用现金", "500.00");
    int64_t stock_id = create_asset(pool, u1, l1, a1, stock_cat1, "宽基ETF", "0");

    test_tx_validation_and_buy_fee_rollback(pool, u1, u2, l1, cash_a, stock_id);
    test_transfer_create_and_paired_delete(pool, u1, u2, l1, cash_a, cash_b);
    test_tx_update_deposit(pool, u1, l1, cash_b);

    int64_t u3 = 0, l3 = 0, a3 = 0, cash_cat3 = 0, stock_cat3 = 0;
    create_user_with_ledger_and_cats(pool, "tx_user_3", &u3, &l3, &a3, &cash_cat3, &stock_cat3);
    test_buy_overdraft_guard_and_negative_balance_ratios(pool, u3, l3, a3, cash_cat3, stock_cat3);

    printf("ALL TRANSACTION & TRANSFER USECASE TESTS PASSED\n");
    return 0;
}
