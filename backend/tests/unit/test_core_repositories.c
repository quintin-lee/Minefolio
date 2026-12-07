#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "application/category/usecases.h"
#include "application/ledger/usecases.h"
#include "common/db.h"
#include "core/financial/decimal.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "infrastructure/repositories/portfolio_repo_impl.h"
#include "infrastructure/repositories/transaction_repo_impl.h"
#include "test_db_setup.h"
#include "csilk/csilk.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
seed_ledger_and_cats(csilk_db_pool_t* pool,
                     int64_t          user_id,
                     int64_t*         out_ledger_id,
                     int64_t*         out_def_acct,
                     int64_t*         out_cash_cat,
                     int64_t*         out_stock_cat,
                     int64_t*         out_loan_cat)
{
    ledger_usecase_result_t lres = {0};
    create_ledger_cmd_t     lcmd = {.user_id = user_id, .name = "仓储测试账本", .currency = "CNY"};
    *out_ledger_id = ledger_usecase_create(pool, &lcmd, &lres);
    assert(*out_ledger_id > 0);

    account_usecase_seed_default(pool, user_id, *out_ledger_id);
    *out_def_acct = account_find_default(pool, user_id, *out_ledger_id);
    assert(*out_def_acct > 0);

    category_usecase_result_t cres = {0};
    create_category_cmd_t     c_cash = {
            .user_id = user_id,
            .ledger_id = *out_ledger_id,
            .name = "现金",
            .type = "asset",
            .asset_type = "cash",
            .currency = "CNY",
    };
    assert(category_usecase_create(pool, &c_cash, out_cash_cat, &cres) == 0);

    create_category_cmd_t c_stock = {
        .user_id = user_id,
        .ledger_id = *out_ledger_id,
        .name = "股票",
        .type = "asset",
        .asset_type = "stock",
        .currency = "CNY",
    };
    assert(category_usecase_create(pool, &c_stock, out_stock_cat, &cres) == 0);

    create_category_cmd_t c_loan = {
        .user_id = user_id,
        .ledger_id = *out_ledger_id,
        .name = "房贷",
        .type = "asset",
        .asset_type = "loan",
        .currency = "CNY",
    };
    assert(category_usecase_create(pool, &c_loan, out_loan_cat, &cres) == 0);
}

static void
test_asset_repo_crud_precision_and_rbac(csilk_db_pool_t* pool,
                                        int64_t          owner_id,
                                        int64_t          member_id,
                                        const char*      member_username,
                                        int64_t          ledger_id,
                                        int64_t          visible_acct_id,
                                        int64_t          hidden_acct_id,
                                        int64_t          cash_cat,
                                        int64_t          stock_cat)
{
    int64_t cash_id = asset_insert_str(pool,
                                       owner_id,
                                       cash_cat,
                                       visible_acct_id,
                                       "高精现金",
                                       "62220001",
                                       "123456.78",
                                       "CNY",
                                       "precision check",
                                       "0",
                                       "0",
                                       "0",
                                       "",
                                       "",
                                       "weighted_average");
    assert(cash_id > 0);

    int64_t hidden_stock_id = asset_insert_str(pool,
                                               owner_id,
                                               stock_cat,
                                               hidden_acct_id,
                                               "私密持仓",
                                               "SH0001",
                                               "5000.00",
                                               "CNY",
                                               "hidden",
                                               "100.0000",
                                               "4800.00",
                                               "50.00",
                                               "600519",
                                               "tencent",
                                               "fifo");
    assert(hidden_stock_id > 0);

    // String decimal verification via db_get_decimal
    csilk_json_t* raw_rows = asset_get_raw(pool, owner_id, cash_id);
    assert(raw_rows != NULL && csilk_json_array_size(raw_rows) == 1);
    decimal_t val_dec = db_get_decimal(csilk_json_array_get(raw_rows, 0), "current_value");
    decimal_t exp_dec = decimal_zero();
    assert(decimal_from_string("123456.78", &exp_dec) == DECIMAL_OK);
    assert(decimal_cmp(val_dec, exp_dec) == 0);
    csilk_json_free(raw_rows);

    // Ownership check & metadata lookup
    char cur[16] = {0};
    assert(asset_get_currency_for_user(pool, owner_id, cash_id, cur, sizeof(cur)) == 0);
    assert(strcmp(cur, "CNY") == 0);
    assert(asset_get_currency_for_user(pool, member_id, cash_id, cur, sizeof(cur)) != 0);

    int64_t got_lid = 0, got_aid = 0;
    assert(asset_get_ledger_and_account(pool, hidden_stock_id, &got_lid, &got_aid) == 0);
    assert(got_lid == ledger_id && got_aid == hidden_acct_id);

    // Add member as viewer and hide hidden_acct_id
    ledger_usecase_result_t lres = {0};
    add_member_cmd_t        mcmd = {
               .ledger_id = ledger_id,
               .user_id = owner_id,
               .username = member_username,
               .role = "viewer",
    };
    assert(ledger_usecase_add_member(pool, &mcmd, &lres) == 0);

    account_usecase_result_t ares = {0};
    assert(account_permission_usecase_set(
               pool, owner_id, ledger_id, hidden_acct_id, member_id, "none", 1, 1, &ares) == 0);

    // Owner sees both assets; member sees only the visible one
    int64_t       owner_total = 0, member_total = 0;
    csilk_json_t* owner_list =
        asset_list_filtered(pool, owner_id, owner_id, ledger_id, 1, 20, NULL, NULL, 0, &owner_total);
    assert(owner_list != NULL && owner_total == 2);
    csilk_json_free(owner_list);

    csilk_json_t* member_list = asset_list_filtered(
        pool, owner_id, member_id, ledger_id, 1, 20, NULL, NULL, 0, &member_total);
    assert(member_list != NULL && member_total == 1);
    csilk_json_free(member_list);

    // Member cannot get hidden asset directly
    csilk_json_t* hidden_res = asset_get(pool, owner_id, member_id, hidden_stock_id);
    assert(hidden_res == NULL || csilk_json_array_size(hidden_res) == 0);
    if (hidden_res) csilk_json_free(hidden_res);

    // asset_update_basic_str & asset_update_position_str return 1 on updated row
    assert(asset_update_basic_str(
               pool, owner_id, cash_id, "高精现金V2", "62220002", "200000.50", "CNY", "upd", "", "") ==
           1);
    assert(asset_update_position_str(pool, owner_id, hidden_stock_id, "55.00", "120.0000", "5800.00") ==
           1);
    csilk_json_t* upd_rows = asset_get_raw(pool, owner_id, hidden_stock_id);
    assert(upd_rows != NULL && csilk_json_array_size(upd_rows) == 1);
    csilk_json_t* updated = csilk_json_array_get(upd_rows, 0);
    assert(fabs(db_get_num(updated, "quantity") - 120.0) < 0.0001);
    assert(fabs(db_get_num(updated, "cost_basis") - 5800.0) < 0.0001);
    csilk_json_free(upd_rows);

    // Leading-zero preservation on fund/stock symbol, account_no, and asset name
    int64_t fund_id = asset_insert_str(pool,
                                       owner_id,
                                       stock_cat,
                                       visible_acct_id,
                                       "005827",
                                       "001234",
                                       "1000.00",
                                       "CNY",
                                       "000999",
                                       "500.0000",
                                       "1000.00",
                                       "2.0000",
                                       "005827",
                                       "fund_cn",
                                       "weighted_average");
    assert(fund_id > 0);

    csilk_json_t* fund_raw = asset_get_raw(pool, owner_id, fund_id);
    assert(fund_raw != NULL && csilk_json_array_size(fund_raw) == 1);
    const csilk_json_t* fr = csilk_json_array_get(fund_raw, 0);
    assert(strcmp(csilk_json_get_string(fr, "symbol"), "005827") == 0);
    assert(strcmp(csilk_json_get_string(fr, "account_no"), "001234") == 0);
    assert(strcmp(csilk_json_get_string(fr, "name"), "005827") == 0);
    assert(strcmp(csilk_json_get_string(fr, "note"), "000999") == 0);
    csilk_json_free(fund_raw);

    assert(asset_update_basic_str(
               pool, owner_id, fund_id, "000001", "009876", "1200.00", "CNY", "000111", "000001", "stock_cn") ==
           1);
    csilk_json_t* fund_upd = asset_get(pool, owner_id, owner_id, fund_id);
    assert(fund_upd != NULL && csilk_json_array_size(fund_upd) == 1);
    const csilk_json_t* fu = csilk_json_array_get(fund_upd, 0);
    assert(strcmp(csilk_json_get_string(fu, "symbol"), "000001") == 0);
    assert(strcmp(csilk_json_get_string(fu, "account_no"), "009876") == 0);
    assert(strcmp(csilk_json_get_string(fu, "name"), "000001") == 0);
    assert(strcmp(csilk_json_get_string(fu, "note"), "000111") == 0);
    csilk_json_free(fund_upd);

    // Usecase create/update leading-zero symbol path (HK 5-digit & fund 6-digit)
    asset_usecase_result_t ures = {0};
    create_asset_cmd_t     uc_create = {
            .user_id = owner_id,
            .ledger_id = ledger_id,
            .category_id = stock_cat,
            .account_id = visible_acct_id,
            .name = "腾讯控股",
            .currency = "HKD",
            .quantity_str = "100",
            .net_value_str = "400",
            .cost_basis_str = "40000",
            .symbol = "00700",
            .quote_source = "stock_hk",
    };
    assert(asset_usecase_create(pool, &uc_create, &ures) == 0 && ures.id > 0);
    int64_t       hk_id = ures.id;

    // Asset create Idempotency-Key deduplication
    create_asset_cmd_t idem_asset = uc_create;
    idem_asset.name = "幂等资产";
    idem_asset.idempotency_key = "sync:assets:11111111-2222-4333-8444-555555555555";
    assert(asset_usecase_create(pool, &idem_asset, &ures) == 0 && ures.id > 0);
    int64_t idem_asset_id = ures.id;
    assert(asset_usecase_create(pool, &idem_asset, &ures) == 0 && ures.id == idem_asset_id);
    csilk_json_t* hk_raw = asset_get_raw(pool, owner_id, hk_id);
    assert(hk_raw != NULL && csilk_json_array_size(hk_raw) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(hk_raw, 0), "symbol"), "00700") == 0);
    csilk_json_free(hk_raw);

    update_asset_cmd_t uc_upd = {
        .user_id = owner_id,
        .id = hk_id,
        .symbol = "000700",
        .quote_source = "fund_cn",
    };
    assert(asset_usecase_update(pool, &uc_upd, &ures) == 0);
    csilk_json_t* hk_upd = asset_get_raw(pool, owner_id, hk_id);
    assert(hk_upd != NULL && csilk_json_array_size(hk_upd) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(hk_upd, 0), "symbol"), "000700") ==
           0);
    csilk_json_free(hk_upd);

    // Account leading-zero account_no preservation on insert & update
    int64_t zero_acct = account_insert(
        pool, owner_id, ledger_id, "001", "bank_card", "004321", "CNY", "", "0088", 1);
    assert(zero_acct > 0);
    csilk_json_t* acct_got = account_get(pool, owner_id, zero_acct);
    assert(acct_got != NULL && csilk_json_array_size(acct_got) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(acct_got, 0), "account_no"),
                  "004321") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(acct_got, 0), "name"), "001") == 0);
    csilk_json_free(acct_got);

    assert(account_update(
               pool, owner_id, zero_acct, "002", "bank_card", "005678", "CNY", "", "0099", 2, 1, 0, 0) ==
           0);
    csilk_json_t* acct_upd = account_get(pool, owner_id, zero_acct);
    assert(acct_upd != NULL && csilk_json_array_size(acct_upd) == 1);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(acct_upd, 0), "account_no"),
                  "005678") == 0);
    assert(strcmp(csilk_json_get_string(csilk_json_array_get(acct_upd, 0), "name"), "002") == 0);
    csilk_json_free(acct_upd);

    printf("  [OK] asset_repo CRUD, decimal boundary, and RBAC filter passed\n");
}

static void
test_tx_and_portfolio_repos(csilk_db_pool_t* pool,
                            int64_t          owner_id,
                            int64_t          ledger_id,
                            int64_t          visible_acct_id,
                            int64_t          cash_cat,
                            int64_t          stock_cat,
                            int64_t          loan_cat)
{
    int64_t cash_id = asset_insert_str(pool,
                                       owner_id,
                                       cash_cat,
                                       visible_acct_id,
                                       "组合现金",
                                       "",
                                       "5000.00",
                                       "CNY",
                                       "",
                                       "0",
                                       "0",
                                       "0",
                                       "",
                                       "",
                                       "weighted_average");
    int64_t stock_id = asset_insert_str(pool,
                                        owner_id,
                                        stock_cat,
                                        visible_acct_id,
                                        "组合股票",
                                        "",
                                        "10000.00",
                                        "CNY",
                                        "",
                                        "100",
                                        "8000.00",
                                        "100.00",
                                        "000001",
                                        "tencent",
                                        "fifo");
    int64_t loan_id = asset_insert_str(pool,
                                       owner_id,
                                       loan_cat,
                                       visible_acct_id,
                                       "组合负债",
                                       "",
                                       "3000.00",
                                       "CNY",
                                       "",
                                       "0",
                                       "0",
                                       "0",
                                       "",
                                       "",
                                       "weighted_average");
    assert(cash_id > 0 && stock_id > 0 && loan_id > 0);

    int64_t tx1 = tx_insert_str(pool,
                                owner_id,
                                stock_id,
                                cash_id,
                                0,
                                "expense",
                                "buy",
                                "in",
                                "out",
                                "2000.00",
                                "100.00",
                                "20",
                                "5.00",
                                "CNY",
                                "2026-11-10",
                                "repo tx1");
    int64_t tx2 = tx_insert_str(pool,
                                owner_id,
                                cash_id,
                                0,
                                0,
                                "income",
                                "deposit",
                                "in",
                                "",
                                "1000.00",
                                "0",
                                "0",
                                "0",
                                "CNY",
                                "2026-11-15",
                                "repo tx2");
    assert(tx1 > 0 && tx2 > 0);

    // Filter by asset_id + date range using mf_sql_builder_t path
    char aid_buf[32];
    snprintf(aid_buf, sizeof(aid_buf), "%lld", (long long)stock_id);
    int64_t       total = 0;
    csilk_json_t* list = tx_list(pool,
                                 owner_id,
                                 ledger_id,
                                 1,
                                 10,
                                 aid_buf,
                                 NULL,
                                 "buy",
                                 NULL,
                                 "2026-11-01",
                                 "2026-11-12",
                                 &total);
    assert(list != NULL && total == 1 && csilk_json_array_size(list) == 1);
    csilk_json_free(list);

    csilk_json_t* monthly = tx_monthly(pool, owner_id, ledger_id, "2026-11");
    assert(monthly != NULL);
    csilk_json_free(monthly);

    // Portfolio repo queries
    csilk_json_t* cat_assets = portfolio_repo_get_category_assets(pool, owner_id, ledger_id);
    assert(cat_assets != NULL && csilk_json_array_size(cat_assets) >= 2);
    csilk_json_free(cat_assets);

    csilk_json_t* liab_assets = portfolio_repo_get_liability_assets(pool, owner_id, ledger_id);
    assert(liab_assets != NULL && csilk_json_array_size(liab_assets) == 1);
    csilk_json_free(liab_assets);

    csilk_json_t* recent = portfolio_repo_get_recent_transactions(pool, owner_id, ledger_id, 5);
    assert(recent != NULL && csilk_json_array_size(recent) >= 2);
    csilk_json_free(recent);

    csilk_json_t* holdings = portfolio_repo_get_holdings_raw(pool, owner_id, ledger_id);
    assert(holdings != NULL && csilk_json_array_size(holdings) >= 1);
    csilk_json_free(holdings);

    // Confirmed daily PnL cannot be downgraded by a later estimated upsert
    assert(portfolio_repo_upsert_daily_pnl(pool,
                                           owner_id,
                                           ledger_id,
                                           stock_id,
                                           "2026-11-10",
                                           "100",
                                           "98.00",
                                           "100.00",
                                           "9800.00",
                                           "10000.00",
                                           "200.00",
                                           "2.0408",
                                           "CNY",
                                           "1.0",
                                           "200.00",
                                           false,
                                           false) == 0);
    assert(portfolio_repo_upsert_daily_pnl(pool,
                                           owner_id,
                                           ledger_id,
                                           stock_id,
                                           "2026-11-10",
                                           "100",
                                           "98.00",
                                           "99.00",
                                           "9800.00",
                                           "9900.00",
                                           "100.00",
                                           "1.0204",
                                           "CNY",
                                           "1.0",
                                           "100.00",
                                           true,
                                           false) == 0);

    csilk_json_t* pnl_rows = csilk_db_query_param_json(
        pool,
        "SELECT CAST(daily_pnl AS TEXT) AS daily_pnl, is_estimated "
        "FROM holding_daily_pnl WHERE asset_id = ? AND pnl_date = '2026-11-10'",
        (const char*[]){aid_buf, NULL});
    assert(pnl_rows != NULL && csilk_json_array_size(pnl_rows) == 1);
    csilk_json_t* pnl_row = csilk_json_array_get(pnl_rows, 0);
    assert(db_get_int(pnl_row, "is_estimated") == 0);
    assert(fabs(db_get_num(pnl_row, "daily_pnl") - 200.0) < 0.01);
    csilk_json_free(pnl_rows);

    printf("  [OK] tx_repo filters and portfolio_repo queries/daily_pnl passed\n");
}

int
main(void)
{
    printf("=== Running Core Repositories Unit Tests ===\n");
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_core_repositories_jwt_secret_32b", 1);

    csilk_db_pool_t* pool = mf_test_db_setup("/tmp/test_mf_core_repositories.db");
    assert(pool != NULL);

    int64_t owner_id = 0, member_id = 0;
    assert(mf_auth_repo_create(pool, "repo_owner", "hash_pw_123456", &owner_id) == 0);
    assert(mf_auth_repo_create(pool, "repo_member", "hash_pw_123456", &member_id) == 0);

    int64_t ledger_id = 0, def_acct = 0, cash_cat = 0, stock_cat = 0, loan_cat = 0;
    seed_ledger_and_cats(
        pool, owner_id, &ledger_id, &def_acct, &cash_cat, &stock_cat, &loan_cat);

    account_usecase_result_t ares = {0};
    create_account_cmd_t     acmd = {
            .user_id = owner_id,
            .ledger_id = ledger_id,
            .name = "隔离账户",
            .institution = "broker",
            .currency = "CNY",
    };
    assert(account_usecase_create(pool, &acmd, &ares) == 0 && ares.id > 0);
    int64_t hidden_acct = ares.id;

    test_asset_repo_crud_precision_and_rbac(
        pool, owner_id, member_id, "repo_member", ledger_id, def_acct, hidden_acct, cash_cat, stock_cat);
    test_tx_and_portfolio_repos(
        pool, owner_id, ledger_id, def_acct, cash_cat, stock_cat, loan_cat);

    printf("ALL CORE REPOSITORY TESTS PASSED\n");
    return 0;
}
