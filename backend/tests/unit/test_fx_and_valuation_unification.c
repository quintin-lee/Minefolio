#include "application/account/usecases.h"
#include "application/asset/commands.h"
#include "application/asset/usecases.h"
#include "application/market/usecases.h"
#include "application/portfolio/analytics_usecase_internal.h"
#include "application/portfolio/usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/market_repo_impl.h"
#include "services/market/exchange_rate_internal.h"
#include "services/market/exchange_rate_service.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_fx_valuation_unification.db";

static csilk_db_pool_t*
setup_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB_PATH);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_fx_valuation_32bytes");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
test_fx_manual_override_and_multi_date_history(csilk_db_pool_t* pool)
{
    printf("  1. Testing FX manual override precedence and per-currency latest dates...\n");

    /* Seed history on different dates for USD vs KRW while exchange_rate_history is fresh */
    assert(csilk_db_exec(pool, "DELETE FROM exchange_rate_history") == 0);
    assert(csilk_db_exec(pool, "DELETE FROM exchange_rates WHERE manual = 1") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO exchange_rate_history (rate_date, base_currency, target_currency, rate) "
               "VALUES "
               "('2026-10-05', 'CNY', 'USD', 7.10), "
               "('2026-10-01', 'CNY', 'KRW', 0.0055), "
               "('2026-10-05', 'USD', 'CNY', 0.140845)") == 0);

    csilk_json_t* all = mf_market_repo_get_all_exchange_rates(pool);
    assert(all != NULL);
    assert(fabs(db_get_num(all, "USD") - 7.10) < 1e-4);
    assert(fabs(db_get_num(all, "KRW") - 0.0055) < 1e-6);
    csilk_json_free(all);

    /* Pin manual USD override (7.35) even when history is cleared or newer live rate arrives */
    assert(csilk_db_exec(pool, "DELETE FROM exchange_rate_history") == 0);
    market_usecase_result_t mres = {0};
    update_exchange_rate_cmd_t fx_cmd = {.currency = "USD", .rate_str = "7.35"};
    assert(market_usecase_update_exchange_rate(pool, &fx_cmd, &mres) == 0);
    assert(exchange_rate_has_manual_override(pool, "USD"));

    /* Simulate newer automatic sync overwriting history row */
    assert(csilk_db_exec(
               pool,
               "INSERT OR REPLACE INTO exchange_rate_history "
               "(rate_date, base_currency, target_currency, rate) "
               "VALUES ('2099-01-01', 'CNY', 'USD', 6.50)") == 0);

    assert(exchange_rate_preload_from_db(pool) == 0);
    double usd_rate = 0.0;
    assert(exchange_rate_get_to_cny_safe("USD", &usd_rate) == 0);
    assert(fabs(usd_rate - 7.35) < 1e-4);

    all = mf_market_repo_get_all_exchange_rates(pool);
    assert(all != NULL);
    assert(fabs(db_get_num(all, "USD") - 7.35) < 1e-4);
    csilk_json_free(all);

    /* Pin even when exchange_rate_history is completely empty */
    assert(csilk_db_exec(pool, "DELETE FROM exchange_rate_history") == 0);
    assert(exchange_rate_preload_from_db(pool) == 0);
    assert(exchange_rate_get_to_cny_safe("USD", &usd_rate) == 0);
    assert(fabs(usd_rate - 7.35) < 1e-4);

    all = mf_market_repo_get_all_exchange_rates(pool);
    assert(fabs(db_get_num(all, "USD") - 7.35) < 1e-4);
    csilk_json_free(all);

    /* Reset manual pin before valuation tests */
    assert(csilk_db_exec(pool, "DELETE FROM exchange_rates WHERE manual = 1") == 0);
    assert(exchange_rate_set("USD", 7.20) == 0);
}

static void
test_accounts_performance_replay_and_v066_indexes(csilk_db_pool_t* pool)
{
    printf("  2. Testing accounts FX/liability total, performance historical FX, replay clamp, and V066 indexes...\n");

    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password, role) VALUES "
                         "(1, 'val_user', 'h', 'user')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledgers (id, name, owner_id, currency, is_default) VALUES "
                         "(1, 'Val Ledger', 1, 'CNY', 1)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES "
                         "(1, 1, 'owner')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO accounts (id, user_id, ledger_id, name, institution, currency) "
                         "VALUES (100, 1, 1, 'MultiCur Acct', 'bank_card', 'CNY')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO categories (id, user_id, name, type, asset_type, icon, ledger_id) "
                         "VALUES "
                         "(10, 1, 'Cash', 'asset', 'cash', 'ph:wallet', 1), "
                         "(11, 1, 'Loan', 'asset', 'loan', 'ph:bank', 1), "
                         "(12, 1, 'Stock', 'asset', 'stock', 'ph:chart', 1)") == 0);

    /* Pin USD=7.00 so mixed-currency account valuation is exact: 100*7.00 + 200.00 - 50.00 = 850.00 */
    assert(csilk_db_exec(pool, "DELETE FROM exchange_rate_history") == 0);
    assert(exchange_rate_set("USD", 7.00) == 0);

    asset_usecase_result_t ares = {0};
    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 10,
                                                      .account_id = 100,
                                                      .name = "USD Cash",
                                                      .current_value_str = "100.00",
                                                      .currency = "USD"},
                                &ares) == 0);
    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 10,
                                                      .account_id = 100,
                                                      .name = "CNY Cash",
                                                      .current_value_str = "200.00",
                                                      .currency = "CNY"},
                                &ares) == 0);
    assert(asset_usecase_create(pool,
                                &(create_asset_cmd_t){.user_id = 1,
                                                      .ledger_id = 1,
                                                      .category_id = 11,
                                                      .account_id = 100,
                                                      .name = "Car Loan",
                                                      .current_value_str = "50.00",
                                                      .currency = "CNY"},
                                &ares) == 0);

    csilk_json_t* acct_list = NULL;
    int64_t       acct_total = 0;
    assert(account_usecase_query(pool, 1, 1, 1, &acct_list, &acct_total) == 0);
    assert(acct_list && csilk_json_array_size(acct_list) == 1);
    const csilk_json_t* acct_row = csilk_json_array_get(acct_list, 0);
    assert(fabs(db_get_num(acct_row, "total_value") - 850.00) < 1e-2);
    csilk_json_free(acct_list);

    /* /performance uses historical tx date FX (6.80) for realized sell instead of spot FX (7.30) */
    assert(csilk_db_exec(pool,
                         "INSERT INTO assets (id, user_id, ledger_id, category_id, account_id, name, "
                         "currency, quantity, cost_basis, net_value, current_value) "
                         "VALUES (500, 1, 1, 12, 100, 'US Equity', 'USD', 0, 0, 15.0, 0)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO exchange_rate_history (rate_date, base_currency, target_currency, rate) "
               "VALUES ('2026-09-10', 'CNY', 'USD', 6.80)") == 0);
    assert(exchange_rate_set("USD", 7.30) == 0);

    assert(csilk_db_exec(pool,
                         "INSERT INTO transactions "
                         "(user_id, ledger_id, asset_id, transaction_type, amount, price_per_unit, "
                         "quantity, fee, currency, transaction_date) VALUES "
                         "(1, 1, 500, 'buy', 100.00, 10.0, 10.0, 0.0, 'USD', '2026-09-01'), "
                         "(1, 1, 500, 'sell', 150.00, 15.0, 10.0, 0.0, 'USD', '2026-09-10')") == 0);

    csilk_json_t*              perf_resp = NULL;
    portfolio_usecase_result_t pres = {0};
    query_portfolio_cmd_t      pcmd = {.user_id = 1, .ledger_id = 1, .base_currency = "CNY"};
    assert(portfolio_usecase_get_performance(pool, &pcmd, &perf_resp, &pres) == 0);
    assert(perf_resp != NULL);
    /* Realized +50 USD at 2026-09-10 FX (6.80) = 340.00 CNY (not spot 365.00 CNY) */
    assert(fabs(db_get_num(perf_resp, "realized_pnl") - 340.00) < 1e-2);
    csilk_json_free(perf_resp);

    /* analytics_apply_tx_to_asset: sell where fee > gross clamps net_out to 0 (ext_cf == 0) */
    analytics_asset_state_t st = {
        .asset_id = 500,
        .currency = CURRENCY_USD,
        .current_qty = decimal_from_int(10),
    };
    analytics_tx_rec_t sell_rec = {0};
    sell_rec.asset_id = 500;
    snprintf(sell_rec.date, sizeof(sell_rec.date), "2026-09-11");
    snprintf(sell_rec.type, sizeof(sell_rec.type), "sell");
    sell_rec.currency = CURRENCY_USD;
    quantity_from_string("1.0", &sell_rec.quantity);
    money_from_string("10.00", CURRENCY_USD, &sell_rec.amount);
    price_from_string("10.00", CURRENCY_USD, &sell_rec.price);
    money_from_string("25.00", CURRENCY_USD, &sell_rec.fee);
    decimal_t ext_cf = analytics_apply_tx_to_asset(&st, &sell_rec, true);
    assert(decimal_is_zero(ext_cf));

    /* Verify all 6 V066 indexes exist */
    static const char* const kV066Indexes[] = {
        "idx_assets_ledger_account",
        "idx_transactions_asset_date_id",
        "idx_transactions_ledger_date",
        "idx_asset_balance_logs_asset_created",
        "idx_exchange_rate_history_cur_date",
        "idx_exchange_rates_manual",
    };
    for (size_t i = 0; i < sizeof(kV066Indexes) / sizeof(kV066Indexes[0]); i++) {
        csilk_json_t* idx_rows = csilk_db_query_param_json(
            pool,
            "SELECT name FROM sqlite_master WHERE type='index' AND name=?",
            (const char*[]){kV066Indexes[i], NULL});
        assert(idx_rows && csilk_json_array_size(idx_rows) == 1);
        csilk_json_free(idx_rows);
    }
}

int
main(void)
{
    printf("=== Running Unit Test: Phase 3 FX Override & Valuation Unification ===\n");
    ledger_register_balance_hooks();
    csilk_db_pool_t* pool = setup_db();

    test_fx_manual_override_and_multi_date_history(pool);
    test_accounts_performance_replay_and_v066_indexes(pool);

    unlink(TEST_DB_PATH);
    printf("🎉 ALL PHASE 3 FX & VALUATION UNIFICATION TESTS PASSED!\n");
    return 0;
}
