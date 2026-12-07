#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "application/category/usecases.h"
#include "application/ledger/usecases.h"
#include "application/portfolio/commands.h"
#include "application/portfolio/usecases.h"
#include "application/transaction/usecases.h"
#include "common/db.h"
#include "core/financial/analytics.h"
#include "core/ledger/ledger_engine.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/market_repo_impl.h"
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
test_date_helpers(void)
{
    int diff = 0;
    assert(mf_analytics_date_diff_days("2024-02-28", "2024-03-01", &diff) == 0);
    assert(diff == 2);

    assert(mf_analytics_date_diff_days("2026-01-01", "2026-03-31", &diff) == 0);
    assert(diff == 89);

    char out[16] = {0};
    assert(mf_analytics_date_add_days("2024-02-28", 2, out, sizeof(out)) == 0);
    assert(strcmp(out, "2024-03-01") == 0);

    assert(mf_analytics_date_add_days("2026-03-01", -1, out, sizeof(out)) == 0);
    assert(strcmp(out, "2026-02-28") == 0);
    printf("  ✓ Date diff/add across leap & non-leap years passed.\n");
}

static void
test_twrr_cashflow_invariance_and_risk(void)
{
    mf_analytics_day_input_t days[4] = {
        {.date = "2026-01-01", .start_nav = 0.0, .end_nav = 1000.0, .net_external_cf = 1000.0},
        {.date = "2026-01-02", .start_nav = 1000.0, .end_nav = 1100.0, .net_external_cf = 0.0},
        {.date = "2026-01-03", .start_nav = 1100.0, .end_nav = 11100.0, .net_external_cf = 10000.0},
        {.date = "2026-01-04", .start_nav = 11100.0, .end_nav = 10545.0, .net_external_cf = 0.0},
    };
    mf_analytics_nav_point_t    pts[4];
    mf_analytics_risk_summary_t sum = {0};

    assert(mf_analytics_calc_twrr_and_risk(days, 4, 0.02, pts, &sum) == 0);
    assert_near(sum.twrr_pct, 4.50, 1e-4, "twrr_pct invariant to deposit");
    assert_near(pts[3].nav_index, 104.50, 1e-4, "final nav_index");
    assert_near(sum.max_drawdown_pct, 5.00, 1e-4, "max_drawdown_pct");
    assert(strcmp(sum.max_drawdown_peak_date, "2026-01-02") == 0);
    assert(strcmp(sum.max_drawdown_trough_date, "2026-01-04") == 0);
    assert(sum.trading_days == 4);
    assert(sum.annualized_volatility_pct > 0.0);
    assert(sum.annualized_valid == false);
    printf("  ✓ TWRR cashflow invariance & drawdown metrics passed.\n");
}

static void
test_xirr_and_benchmark(void)
{
    mf_analytics_cashflow_t cfs[2] = {
        {.date = "2025-01-01", .amount = -10000.0},
        {.date = "2026-01-01", .amount = 11000.0},
    };
    double xirr  = 0.0;
    bool   valid = false;
    assert(mf_analytics_calc_xirr(cfs, 2, &xirr, &valid) == 0);
    assert(valid == true);
    assert_near(xirr, 10.0, 0.05, "xirr 1-year 10%");

    /* Single-direction cashflow cannot define IRR */
    mf_analytics_cashflow_t invalid_cfs[2] = {
        {.date = "2025-01-01", .amount = 1000.0},
        {.date = "2026-01-01", .amount = 1100.0},
    };
    assert(mf_analytics_calc_xirr(invalid_cfs, 2, &xirr, &valid) == 0);
    assert(valid == false);

    /* Benchmark alignment with missing intermediate bar forward-fill */
    mf_analytics_nav_point_t navs[3] = {
        {.date = "2026-01-01", .cumulative_pct = 0.0},
        {.date = "2026-01-02", .cumulative_pct = 4.0},
        {.date = "2026-01-03", .cumulative_pct = 10.0},
    };
    mf_analytics_benchmark_bar_t bars[2] = {
        {.date = "2026-01-01", .close_price = 3000.0},
        {.date = "2026-01-03", .close_price = 3150.0},
    };
    mf_analytics_benchmark_point_t bpts[3];
    double                         bench_cum = 0.0, excess = 0.0;
    bool                           has_data = false;
    assert(mf_analytics_align_benchmark(
               navs, 3, bars, 2, bpts, &bench_cum, &excess, &has_data) == 0);
    assert(has_data == true);
    assert_near(bpts[1].cumulative_pct, 0.0, 1e-4, "forward-fill day2");
    assert_near(bench_cum, 5.0, 1e-4, "benchmark +5%");
    assert_near(excess, 5.0, 1e-4, "excess +5%");
    printf("  ✓ XIRR solver & benchmark alignment passed.\n");
}

static void
seed_asset_px(csilk_db_pool_t* pool, int64_t asset_id, const char* date_str, double px)
{
    char aid_s[32], px_s[32];
    snprintf(aid_s, sizeof(aid_s), "%lld", (long long)asset_id);
    snprintf(px_s, sizeof(px_s), "%.4f", px);
    int rc = csilk_db_exec_param(
        pool,
        "INSERT INTO asset_price_history (asset_id, price_date, price, prev_price, currency, "
        "is_estimated, price_source) VALUES (?, ?, ?, 0, 'CNY', 0, 'unit_test')",
        (const char*[]){aid_s, date_str, px_s, NULL});
    assert(rc >= 0);
}

static void
test_e2e_portfolio_analytics_usecase(csilk_db_pool_t* pool)
{
    int64_t uid = 0;
    assert(mf_auth_repo_create(pool, "analytics_user", "hash_pw_123456", &uid) == 0);
    ledger_usecase_result_t lres = {0};
    create_ledger_cmd_t     lcmd = {.user_id = uid, .name = "Main", .currency = "CNY"};
    int64_t                 lid  = ledger_usecase_create(pool, &lcmd, &lres);
    assert(lid > 0);
    account_usecase_seed_default(pool, uid, lid);
    int64_t acc_id = account_find_default(pool, uid, lid);
    assert(acc_id > 0);

    category_usecase_result_t cres     = {0};
    int64_t                   cash_cat = 0, stock_cat = 0;
    create_category_cmd_t     c1 = {.user_id = uid,
                                    .ledger_id = lid,
                                    .name = "Cash",
                                    .type = "asset",
                                    .asset_type = "cash",
                                    .currency = "CNY"};
    assert(category_usecase_create(pool, &c1, &cash_cat, &cres) == 0);
    create_category_cmd_t c2 = {.user_id = uid,
                                .ledger_id = lid,
                                .name = "Stock",
                                .type = "asset",
                                .asset_type = "stock",
                                .currency = "CNY"};
    assert(category_usecase_create(pool, &c2, &stock_cat, &cres) == 0);

    asset_usecase_result_t ares   = {0};
    create_asset_cmd_t     a_cash = {.user_id = uid,
                                     .ledger_id = lid,
                                     .account_id = acc_id,
                                     .category_id = cash_cat,
                                     .name = "Wallet",
                                     .current_value_str = "50000.00",
                                     .currency = "CNY"};
    assert(asset_usecase_create(pool, &a_cash, &ares) == 0);
    int64_t cash_id = ares.id;

    create_asset_cmd_t a_stk = {.user_id = uid,
                                .ledger_id = lid,
                                .account_id = acc_id,
                                .category_id = stock_cat,
                                .name = "AlphaEquity",
                                .current_value_str = "0",
                                .currency = "CNY",
                                .cost_method = "weighted_average"};
    assert(asset_usecase_create(pool, &a_stk, &ares) == 0);
    int64_t stock_id = ares.id;

    tx_usecase_result_t tres = {0};
    create_tx_cmd_t     buy  = {.user_id = uid,
                                .ledger_id = lid,
                                .asset_id = stock_id,
                                .linked_asset_id = cash_id,
                                .type = "buy",
                                .amount_str = "10000.00",
                                .price_str = "100.00",
                                .quantity_str = "100",
                                .fee_str = "0",
                                .currency = "CNY",
                                .date = "2026-01-01 10:00:00"};
    assert(tx_usecase_create(pool, &buy, &tres) == 0);

    create_tx_cmd_t split = {.user_id = uid,
                             .ledger_id = lid,
                             .asset_id = stock_id,
                             .type = "split",
                             .amount_str = "0",
                             .quantity_str = "2",
                             .currency = "CNY",
                             .date = "2026-02-01 10:00:00"};
    assert(tx_usecase_create(pool, &split, &tres) == 0);

    create_tx_cmd_t drip = {.user_id = uid,
                            .ledger_id = lid,
                            .asset_id = stock_id,
                            .type = "drip",
                            .amount_str = "600.00",
                            .price_str = "60.00",
                            .quantity_str = "10",
                            .fee_str = "0",
                            .currency = "CNY",
                            .date = "2026-03-01 10:00:00"};
    assert(tx_usecase_create(pool, &drip, &tres) == 0);

    seed_asset_px(pool, stock_id, "2026-01-01", 100.0);
    seed_asset_px(pool, stock_id, "2026-01-15", 110.0);
    seed_asset_px(pool, stock_id, "2026-02-01", 55.0);
    seed_asset_px(pool, stock_id, "2026-03-01", 60.0);
    seed_asset_px(pool, stock_id, "2026-03-31", 60.0);

    assert(mf_market_repo_upsert_index_history(
               pool, "sh000300", "2026-01-01", 3000.0, 3000.0, "CNY") == 0);
    assert(mf_market_repo_upsert_index_history(
               pool, "sh000300", "2026-03-31", 3150.0, 3140.0, "CNY") == 0);

    query_portfolio_analytics_cmd_t cmd = {
        .user_id          = uid,
        .ledger_id        = lid,
        .period           = "90d",
        .benchmark_symbol = "sh000300",
        .base_currency    = "CNY",
        .as_of_date       = "2026-03-31",
        .risk_free_annual = 0.02,
        .allow_backfill   = false,
    };
    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t res  = {0};
    assert(portfolio_usecase_get_analytics(pool, &cmd, &resp, &res) == 0);
    assert(resp != NULL && res.code == 0);
    assert(csilk_json_get_bool(resp, "has_data") == true);

    csilk_json_t* metrics = csilk_json_get_object(resp, "metrics");
    csilk_json_t* bench   = csilk_json_get_object(resp, "benchmark");
    csilk_json_t* series  = csilk_json_get_array(resp, "series");
    assert(metrics && bench && series);
    assert(csilk_json_array_size(series) == 90);
    assert_near(db_get_num(metrics, "twrr_pct"), 26.0, 0.25, "E2E TWRR across split & DRIP");
    assert(csilk_json_get_bool(metrics, "xirr_valid") == true);
    assert(db_get_num(metrics, "xirr_pct") > 50.0);
    assert_near(db_get_num(metrics, "end_market_value"), 12600.0, 0.1, "E2E end_market_value");

    assert(csilk_json_get_bool(bench, "has_data") == true);
    assert_near(db_get_num(bench, "cumulative_pct"), 5.0, 0.05, "E2E benchmark +5%");
    assert_near(db_get_num(bench, "excess_pct"), 21.0, 0.3, "E2E excess +21%");
    csilk_json_free(resp);

    /* Empty user check */
    int64_t uid_empty = 0;
    assert(mf_auth_repo_create(pool, "analytics_empty", "hash_pw_123456", &uid_empty) == 0);
    cmd.user_id   = uid_empty;
    cmd.ledger_id = 0;
    resp          = NULL;
    assert(portfolio_usecase_get_analytics(pool, &cmd, &resp, &res) == 0);
    assert(resp != NULL);
    assert(csilk_json_get_bool(resp, "has_data") == false);
    assert(csilk_json_array_size(csilk_json_get_array(resp, "series")) == 0);
    csilk_json_free(resp);

    printf("  ✓ E2E SQLite portfolio analytics (split, DRIP, sh000300 benchmark) passed.\n");
}

int
main(void)
{
    printf("=== Running Unit Test: Portfolio Analytics ===\n");
    ledger_register_balance_hooks();
    test_date_helpers();
    test_twrr_cashflow_invariance_and_risk();
    test_xirr_and_benchmark();

    const char* db_file = "/tmp/test_portfolio_analytics.db";
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_file, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_portfolio_analytics_jwt_32b", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_file);
    assert(pool != NULL);
    test_e2e_portfolio_analytics_usecase(pool);

    printf("All portfolio analytics tests passed!\n");
    return 0;
}
