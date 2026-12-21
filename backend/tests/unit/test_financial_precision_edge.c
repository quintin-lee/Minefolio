#include <assert.h>
#include "test_db_setup.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "core/financial/money.h"
#include "domain/market/rules.h"
#include "application/asset/usecases.h"
#include "application/portfolio/usecases.h"
#include "application/transaction/usecases.h"
#include "core/ledger/ledger_engine.h"
#include "common/balance.h"
#include "common/ledger_utils.h"
#include "domain/asset/repository.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "common/db.h"
#include "csilk/csilk.h"

static void
init_precision_test_db(const char* db_path)
{
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_fin_precision_secret_32bytes!", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);
}


int main(void) {
    ledger_register_balance_hooks();
    printf("Running test_financial_precision_edge...\n");

    /* 1. Test precision multiplication: 1000.0000 shares @ 19.99 CNY */
    quantity_t qty;
    assert(quantity_from_double(1000.0, 4, &qty) == DECIMAL_OK);

    price_t price;
    assert(price_from_double(19.99, 4, CURRENCY_CNY, &price) == DECIMAL_OK);

    money_t total_val;
    assert(price_times_quantity(price, qty, &total_val) == DECIMAL_OK);

    /* 2. Verify exact balance without float residual */
    char val_str[64];
    money_to_string(total_val, val_str, sizeof(val_str));
    assert(strcmp(val_str, "19990.00") == 0);

    /* 3. Test exact delta subtraction with 3-arg money_sub */
    money_t old_val;
    assert(money_from_double(19900.00, CURRENCY_CNY, &old_val) == DECIMAL_OK);

    money_t delta;
    assert(money_sub(total_val, old_val, &delta) == DECIMAL_OK);

    char delta_str[64];
    money_to_string(delta, delta_str, sizeof(delta_str));
    assert(strcmp(delta_str, "90.00") == 0);

    /* 4. Directly test mf_market_rule_calc_sync_delta calculation */
    price_t p_old;
    assert(price_from_double(0.0, 4, CURRENCY_CNY, &p_old) == DECIMAL_OK);
    price_t p_new = price;
    money_t sync_delta;
    mf_market_rule_calc_sync_delta(p_old, p_new, qty, CURRENCY_CNY, &sync_delta);
    char sync_delta_str[64];
    money_to_string(sync_delta, sync_delta_str, sizeof(sync_delta_str));
    assert(strcmp(sync_delta_str, "19990.00") == 0);

    printf("PASS: test_financial_precision_edge (core) completed, testing trend decimal precision...\n");

    /* 5. Verify portfolio_usecase_get_dashboard_summary trend avoids float accumulation drift:
     *    1e15 + 0.05 + 0.05 - 1e15 in IEEE-754 double collapses to 0.00 because ULP(1e15) = 0.125,
     *    whereas 128-bit decimal_t accumulation preserves exact 0.10 net_worth. */
    const char* db_file = "/tmp/test_financial_precision_trend.db";
    init_precision_test_db(db_file);
    csilk_db_pool_t* pool = db_get_pool();

    assert(csilk_db_exec(pool,
                         "INSERT INTO users (id, username, password) VALUES (1, 'ptester', 'h')") ==
           0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO ledgers (id, owner_id, name, currency, is_default) "
               "VALUES (1, 1, 'Main', 'CNY', 1)") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO ledger_members (ledger_id, user_id, role) "
                         "VALUES (1, 1, 'owner')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO categories (id, user_id, ledger_id, name, type, asset_type) "
               "VALUES (10, 1, 1, 'Cash', 'expense', 'cash'), "
               "(11, 1, 1, 'Loan', 'expense', 'loan')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, ledger_id, category_id, name, currency, "
               "current_value, created_at) VALUES "
               "(101, 1, 1, 10, 'BigCash', 'CNY', 1000000000000000.0, '2020-01-01 00:00:00'), "
               "(102, 1, 1, 10, 'PennyA', 'CNY', 0.05, '2020-01-01 00:00:00'), "
               "(103, 1, 1, 10, 'PennyB', 'CNY', 0.05, '2020-01-01 00:00:00'), "
               "(104, 1, 1, 11, 'BigLoan', 'CNY', 1000000000000000.0, '2020-01-01 00:00:00')") ==
           0);

    query_portfolio_cmd_t qcmd = {
        .user_id = 1,
        .ledger_id = 1,
        .base_currency = "CNY",
    };
    csilk_json_t*              resp = NULL;
    portfolio_usecase_result_t pres = {0};
    assert(portfolio_usecase_get_dashboard_summary(pool, &qcmd, &resp, &pres) == 0 && resp != NULL);

    const csilk_json_t* trend = csilk_json_get(resp, "trend");
    assert(trend && csilk_json_array_size(trend) == 30);
    const csilk_json_t* today_pt = csilk_json_array_get(trend, 29);
    double              net_worth = db_get_num(today_pt, "net_worth");
    assert(fabs(net_worth - 0.10) < 0.001);

    csilk_json_free(resp);

    /* 6. Verify 8-decimal crypto precision across db_get_decimal, tx_usecase_create, and rebuild */
    csilk_json_t* num_obj = csilk_json_object();
    csilk_json_add_number(num_obj, "btc_qty", 0.00001234);
    csilk_json_add_number(num_obj, "btc_price", 68000.12345678);
    csilk_json_add_number(num_obj, "whole_amt", 100.0);

    quantity_t q_small = db_get_quantity(num_obj, "btc_qty");
    char       q_small_str[64] = {0};
    quantity_to_string_fixed(q_small, 8, q_small_str, sizeof(q_small_str));
    assert(strcmp(q_small_str, "0.00001234") == 0);

    price_t p_btc = db_get_price(num_obj, "btc_price", CURRENCY_USD);
    char    p_btc_str[64] = {0};
    price_to_string_fixed(p_btc, 8, p_btc_str, sizeof(p_btc_str));
    assert(strcmp(p_btc_str, "68000.12345678") == 0);

    decimal_t d_whole = db_get_decimal(num_obj, "whole_amt");
    assert(d_whole.scale == 0);
    assert(decimal_cmp(d_whole, decimal_from_int(100)) == 0);
    csilk_json_free(num_obj);

    assert(csilk_db_exec(
               pool,
               "INSERT INTO categories (id, user_id, ledger_id, name, type, asset_type) "
               "VALUES (12, 1, 1, 'Crypto', 'expense', 'crypto')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, ledger_id, category_id, name, currency, "
               "quantity, cost_basis, net_value, current_value) VALUES "
               "(105, 1, 1, 12, 'BTC', 'USD', 0, 0, 0, 0)") == 0);

    create_tx_cmd_t buy_btc = {
        .user_id = 1,
        .ledger_id = 1,
        .asset_id = 105,
        .linked_asset_id = 0,
        .category_id = 12,
        .type = "buy",
        .amount_str = "0.84",
        .price_str = "68000.12345678",
        .quantity_str = "0.00001234",
        .fee_str = "0",
        .currency = "USD",
        .note = "precision test",
        .date = "2026-01-15",
    };
    tx_usecase_result_t tx_res = {0};
    assert(tx_usecase_create(pool, &buy_btc, &tx_res) == 0);

    csilk_json_t* btc_rows = csilk_db_query_param_json(
        pool, "SELECT quantity FROM assets WHERE id=105", (const char*[]){NULL});
    assert(btc_rows && csilk_json_array_size(btc_rows) == 1);
    quantity_t stored_btc = db_get_quantity(csilk_json_array_get(btc_rows, 0), "quantity");
    char       stored_btc_str[64] = {0};
    quantity_to_string_fixed(stored_btc, 8, stored_btc_str, sizeof(stored_btc_str));
    assert(strcmp(stored_btc_str, "0.00001234") == 0);
    csilk_json_free(btc_rows);

    ledger_position_state_t pos_state = {0};
    assert(ledger_rebuild_position(pool, 1, 105, &pos_state) == 0);
    char reb_qty_str[64] = {0};
    quantity_to_string_fixed(pos_state.quantity, 8, reb_qty_str, sizeof(reb_qty_str));
    assert(strcmp(reb_qty_str, "0.00001234") == 0);

    /* 7. Verify lossless string boundary beyond IEEE-754 double 53-bit exactness */
    csilk_json_t* str_obj = csilk_json_object();
    csilk_json_add_string(str_obj, "amount", "9007199254740993.25");
    char        amt_buf[64] = {0};
    const char* raw_amt = db_get_decimal_str(str_obj, "amount", amt_buf, sizeof(amt_buf));
    assert(raw_amt != NULL && strcmp(raw_amt, "9007199254740993.25") == 0);
    money_t big_m = money_zero(CURRENCY_CNY);
    assert(mf_parse_money_str_or_double(raw_amt, 0.0, CURRENCY_CNY, &big_m) == DECIMAL_OK);
    char big_m_str[64] = {0};
    money_to_string(big_m, big_m_str, sizeof(big_m_str));
    assert(strcmp(big_m_str, "9007199254740993.25") == 0);
    csilk_json_free(str_obj);

    /* 8. Verify 8-decimal string-only create_asset_cmd_t & create_tx_cmd_t */
    create_asset_cmd_t acmd = {
        .user_id = 1,
        .ledger_id = 1,
        .category_id = 12,
        .name = "ETH-Prec",
        .currency = "USD",
        .quantity_str = "123456.12345678",
        .net_value_str = "98765.87654321",
        .cost_basis_str = "1000.00",
    };
    asset_usecase_result_t ares = {0};
    assert(asset_usecase_create(pool, &acmd, &ares) == 0 && ares.id > 0);
    mf_asset_t found_eth = {0};
    assert(mf_asset_repo_find_by_id(pool, 1, ares.id, &found_eth) == 0);
    char fq[64] = {0}, fnv[64] = {0};
    quantity_to_string_fixed(found_eth.quantity, 8, fq, sizeof(fq));
    price_to_string_fixed(found_eth.net_value, 8, fnv, sizeof(fnv));
    assert(strcmp(fq, "123456.12345678") == 0);
    assert(strcmp(fnv, "98765.87654321") == 0);

    create_tx_cmd_t buy_sat = {
        .user_id = 1,
        .ledger_id = 1,
        .asset_id = ares.id,
        .category_id = 12,
        .type = "buy",
        .amount_str = "1.00",
        .price_str = "100000.00000000",
        .quantity_str = "0.00000001",
        .fee_str = "0",
        .currency = "USD",
        .date = "2026-01-20",
    };
    memset(&tx_res, 0, sizeof(tx_res));
    assert(tx_usecase_create(pool, &buy_sat, &tx_res) == 0);
    memset(&found_eth, 0, sizeof(found_eth));
    assert(mf_asset_repo_find_by_id(pool, 1, ares.id, &found_eth) == 0);
    quantity_to_string_fixed(found_eth.quantity, 8, fq, sizeof(fq));
    assert(strcmp(fq, "123456.12345679") == 0);

    /* 9. Verify fixed-point FX service storage & cross-rate computation */
    decimal_t usd_r = decimal_zero(), hkd_r = decimal_zero();
    assert(decimal_from_string("7.234567", &usd_r) == DECIMAL_OK);
    assert(decimal_from_string("0.923456", &hkd_r) == DECIMAL_OK);
    assert(exchange_rate_set_decimal("USD", usd_r) == 0);
    assert(exchange_rate_set_decimal("HKD", hkd_r) == 0);
    decimal_t got_usd = decimal_zero();
    assert(exchange_rate_get_to_cny_dec("USD", &got_usd) == 0);
    char got_usd_s[64] = {0};
    decimal_to_string_fixed(got_usd, 6, got_usd_s, sizeof(got_usd_s));
    assert(strcmp(got_usd_s, "7.234567") == 0);

    rate_t    cross = exchange_rate_get_rate(CURRENCY_USD, CURRENCY_HKD);
    decimal_t expected_cross = decimal_zero();
    assert(decimal_div(usd_r, hkd_r, 8, ROUND_HALF_UP, &expected_cross) == DECIMAL_OK);
    assert(decimal_cmp(cross.factor, expected_cross) == 0);

    /* 10. Verify asset_update_basic_str records exact fixed-point delta log */
    create_asset_cmd_t ccmd = {
        .user_id = 1,
        .ledger_id = 1,
        .category_id = 10,
        .name = "CashDelta",
        .currency = "CNY",
        .current_value_str = "1000000.10",
    };
    memset(&ares, 0, sizeof(ares));
    assert(asset_usecase_create(pool, &ccmd, &ares) == 0 && ares.id > 0);
    assert(asset_update_basic_str(
               pool, 1, ares.id, "CashDelta", "", "1000000.30", "CNY", "", "", "") != 0);
    char id_buf[32];
    snprintf(id_buf, sizeof(id_buf), "%lld", (long long)ares.id);
    csilk_json_t* drows = csilk_db_query_param_json(
        pool,
        "SELECT CAST(delta AS TEXT) AS delta FROM asset_balance_logs "
        "WHERE asset_id=? AND source_type='adjustment' ORDER BY id DESC LIMIT 1",
        (const char*[]){id_buf, NULL});
    assert(drows && csilk_json_array_size(drows) == 1);
    money_t delta_m = db_get_money(csilk_json_array_get(drows, 0), "delta", CURRENCY_CNY);
    char    delta_m_str[64] = {0};
    money_to_string(delta_m, delta_m_str, sizeof(delta_m_str));
    assert(strcmp(delta_m_str, "0.20") == 0);
    csilk_json_free(drows);

    /* 11. Verify cross-currency (USD -> CNY & HKD) holding_daily_pnl & rate_from_decimal precision */
    assert(csilk_db_exec(pool,
                         "INSERT INTO exchange_rate_history "
                         "(rate_date, base_currency, target_currency, rate) VALUES "
                         "('2026-02-01', 'CNY', 'USD', '7.234567'), "
                         "('2026-02-01', 'CNY', 'HKD', '0.923456')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO categories (id, user_id, ledger_id, name, type, asset_type) "
                         "VALUES (13, 1, 1, 'USStock', 'expense', 'stock')") == 0);
    create_asset_cmd_t usd_acmd = {
        .user_id = 1,
        .ledger_id = 1,
        .category_id = 13,
        .name = "AAPL-USD",
        .currency = "USD",
        .quantity_str = "0",
        .net_value_str = "100.00000000",
    };
    memset(&ares, 0, sizeof(ares));
    assert(asset_usecase_create(pool, &usd_acmd, &ares) == 0 && ares.id > 0);
    int64_t usd_aid = ares.id;

    create_tx_cmd_t buy_usd = {
        .user_id = 1,
        .ledger_id = 1,
        .asset_id = usd_aid,
        .category_id = 13,
        .type = "buy",
        .amount_str = "10000.00",
        .price_str = "100.00000000",
        .quantity_str = "100.00000000",
        .fee_str = "0",
        .currency = "USD",
        .date = "2026-01-31",
    };
    memset(&tx_res, 0, sizeof(tx_res));
    assert(tx_usecase_create(pool, &buy_usd, &tx_res) == 0);

    quantity_t qty_100 = quantity_zero();
    price_t    p_100 = price_zero(CURRENCY_USD), p_103 = price_zero(CURRENCY_USD);
    assert(quantity_from_string("100.00000000", &qty_100) == DECIMAL_OK);
    assert(price_from_string("100.00000000", CURRENCY_USD, &p_100) == DECIMAL_OK);
    assert(price_from_string("103.33330000", CURRENCY_USD, &p_103) == DECIMAL_OK);
    assert(portfolio_usecase_record_asset_daily_pnl(
               pool, 1, 1, usd_aid, "2026-02-01", qty_100, p_100, p_103, CURRENCY_USD, false) ==
           0);

    char usd_aid_buf[32];
    snprintf(usd_aid_buf, sizeof(usd_aid_buf), "%lld", (long long)usd_aid);
    csilk_json_t* hdp_rows = csilk_db_query_param_json(
        pool,
        "SELECT CAST(daily_pnl AS TEXT) AS daily_pnl, "
        "CAST(daily_pnl_pct AS TEXT) AS daily_pnl_pct, "
        "CAST(fx_rate_to_cny AS TEXT) AS fx_rate_to_cny, "
        "CAST(daily_pnl_cny AS TEXT) AS daily_pnl_cny "
        "FROM holding_daily_pnl WHERE asset_id=? AND pnl_date='2026-02-01'",
        (const char*[]){usd_aid_buf, NULL});
    assert(hdp_rows && csilk_json_array_size(hdp_rows) == 1);
    const csilk_json_t* hdp_row = csilk_json_array_get(hdp_rows, 0);
    percentage_t        stored_pct = db_get_percentage(hdp_row, "daily_pnl_pct");
    char                stored_pct_s[64] = {0};
    percentage_to_string_fixed(stored_pct, 4, stored_pct_s, sizeof(stored_pct_s));
    assert(strcmp(stored_pct_s, "3.3333") == 0);

    money_t usd_pnl_m = db_get_money(hdp_row, "daily_pnl", CURRENCY_USD);
    money_t cny_pnl_m = db_get_money(hdp_row, "daily_pnl_cny", CURRENCY_CNY);
    rate_t  fx_usd_cny = rate_from_decimal(usd_r, CURRENCY_USD, CURRENCY_CNY);
    money_t exp_cny_pnl = money_zero(CURRENCY_CNY);
    assert(rate_convert_money(usd_pnl_m, fx_usd_cny, &exp_cny_pnl) == DECIMAL_OK);
    assert(money_cmp(cny_pnl_m, exp_cny_pnl) == 0);
    decimal_t stored_fx = db_get_decimal(hdp_row, "fx_rate_to_cny");
    assert(decimal_cmp(stored_fx, usd_r) == 0);
    csilk_json_free(hdp_rows);

    query_daily_pnl_cmd_t q_cny = {
        .user_id = 1,
        .ledger_id = 1,
        .asset_id = usd_aid,
        .month = "2026-02",
        .base_currency = "CNY",
    };
    csilk_json_t* cny_resp = NULL;
    memset(&pres, 0, sizeof(pres));
    assert(portfolio_usecase_get_daily_pnl_history(pool, &q_cny, &cny_resp, &pres) == 0 &&
           cny_resp != NULL);
    const csilk_json_t* cny_days = csilk_json_get(cny_resp, "days");
    assert(cny_days && csilk_json_array_size(cny_days) == 1);
    const csilk_json_t* cny_d0 = csilk_json_array_get(cny_days, 0);
    money_t             m_pmv_usd = money_zero(CURRENCY_USD), m_mv_usd = money_zero(CURRENCY_USD);
    assert(money_from_string("10000.00", CURRENCY_USD, &m_pmv_usd) == DECIMAL_OK);
    assert(money_from_string("10333.33", CURRENCY_USD, &m_mv_usd) == DECIMAL_OK);
    money_t exp_pmv_cny = money_zero(CURRENCY_CNY), exp_mv_cny = money_zero(CURRENCY_CNY);
    assert(rate_convert_money(m_pmv_usd, fx_usd_cny, &exp_pmv_cny) == DECIMAL_OK);
    assert(rate_convert_money(m_mv_usd, fx_usd_cny, &exp_mv_cny) == DECIMAL_OK);
    assert(fabs(db_get_num(cny_d0, "daily_pnl") - money_to_double(exp_cny_pnl)) < 1e-6);
    assert(fabs(db_get_num(cny_d0, "prev_market_value") - money_to_double(exp_pmv_cny)) < 1e-6);
    assert(fabs(db_get_num(cny_d0, "market_value") - money_to_double(exp_mv_cny)) < 1e-6);
    assert(fabs(db_get_num(cny_resp, "period_pnl") - money_to_double(exp_cny_pnl)) < 1e-6);
    csilk_json_free(cny_resp);

    query_daily_pnl_cmd_t q_hkd = {
        .user_id = 1,
        .ledger_id = 1,
        .asset_id = usd_aid,
        .month = "2026-02",
        .base_currency = "HKD",
    };
    csilk_json_t* hkd_resp = NULL;
    memset(&pres, 0, sizeof(pres));
    assert(portfolio_usecase_get_daily_pnl_history(pool, &q_hkd, &hkd_resp, &pres) == 0 &&
           hkd_resp != NULL);
    const csilk_json_t* hkd_days = csilk_json_get(hkd_resp, "days");
    assert(hkd_days && csilk_json_array_size(hkd_days) == 1);
    const csilk_json_t* hkd_d0 = csilk_json_array_get(hkd_days, 0);
    rate_t              fx_usd_hkd = rate_from_decimal(expected_cross, CURRENCY_USD, CURRENCY_HKD);
    money_t             exp_pnl_hkd = money_zero(CURRENCY_HKD);
    money_t             exp_pmv_hkd = money_zero(CURRENCY_HKD);
    money_t             exp_mv_hkd = money_zero(CURRENCY_HKD);
    assert(rate_convert_money(usd_pnl_m, fx_usd_hkd, &exp_pnl_hkd) == DECIMAL_OK);
    assert(rate_convert_money(m_pmv_usd, fx_usd_hkd, &exp_pmv_hkd) == DECIMAL_OK);
    assert(rate_convert_money(m_mv_usd, fx_usd_hkd, &exp_mv_hkd) == DECIMAL_OK);
    assert(fabs(db_get_num(hkd_d0, "daily_pnl") - money_to_double(exp_pnl_hkd)) < 1e-6);
    assert(fabs(db_get_num(hkd_d0, "prev_market_value") - money_to_double(exp_pmv_hkd)) < 1e-6);
    assert(fabs(db_get_num(hkd_d0, "market_value") - money_to_double(exp_mv_hkd)) < 1e-6);
    csilk_json_free(hkd_resp);

    /* 12. Verify 8-decimal decimal_t fx_rate_to_cny preservation across apply & reverse */
    decimal_t exact_fx = decimal_zero();
    assert(decimal_from_string("7.12345679", &exact_fx) == DECIMAL_OK);
    price_t p_fx_src = price_zero(CURRENCY_USD);
    assert(price_from_string("10.00000000", CURRENCY_USD, &p_fx_src) == DECIMAL_OK);
    price_t p_fx_conv =
        balance_convert_price_fx_at_dec(pool, p_fx_src, CURRENCY_CNY, exact_fx, "2026-03-01");
    char p_fx_conv_str[64] = {0};
    price_to_string_fixed(p_fx_conv, 8, p_fx_conv_str, sizeof(p_fx_conv_str));
    assert(strcmp(p_fx_conv_str, "71.23456790") == 0);

    assert(csilk_db_exec(pool,
                         "INSERT INTO exchange_rate_history "
                         "(rate_date, base_currency, target_currency, rate) VALUES "
                         "('2026-03-01', 'CNY', 'USD', '7.12345679')") == 0);
    create_asset_cmd_t cny_fx_cmd = {
        .user_id = 1,
        .ledger_id = 1,
        .category_id = 10,
        .name = "CashFxClosure",
        .currency = "CNY",
        .current_value_str = "10000.00",
    };
    memset(&ares, 0, sizeof(ares));
    assert(asset_usecase_create(pool, &cny_fx_cmd, &ares) == 0 && ares.id > 0);
    int64_t cny_fx_aid = ares.id;

    money_t usd_fx_amt = money_zero(CURRENCY_USD);
    assert(money_from_string("1000000.00", CURRENCY_USD, &usd_fx_amt) == DECIMAL_OK);
    ledger_tx_t fx_tx = {
        .user_id = 1,
        .ledger_id = 1,
        .asset_id = cny_fx_aid,
        .category_id = 10,
        .type = LEDGER_TX_DEPOSIT,
        .type_str = "deposit",
        .amount = usd_fx_amt,
        .fee = money_zero(CURRENCY_USD),
        .tx_date = "2026-03-01 12:00:00",
        .note = "fx 8-decimal closure",
    };
    assert(ledger_apply_tx(pool, &fx_tx) == 0 && fx_tx.id > 0);

    csilk_json_t* old_fx_rows = tx_get_old(pool, 1, fx_tx.id);
    assert(old_fx_rows && csilk_json_array_size(old_fx_rows) == 1);
    decimal_t tx_old_fx =
        db_get_decimal(csilk_json_array_get(old_fx_rows, 0), "fx_rate_to_cny");
    assert(decimal_cmp(tx_old_fx, exact_fx) == 0);
    csilk_json_free(old_fx_rows);

    char cny_fx_aid_buf[32];
    snprintf(cny_fx_aid_buf, sizeof(cny_fx_aid_buf), "%lld", (long long)cny_fx_aid);
    csilk_json_t* bal_after_apply = csilk_db_query_param_json(
        pool,
        "SELECT CAST(current_value AS TEXT) AS current_value FROM assets WHERE id=?",
        (const char*[]){cny_fx_aid_buf, NULL});
    assert(bal_after_apply && csilk_json_array_size(bal_after_apply) == 1);
    money_t bal_apply_m = db_get_money(
        csilk_json_array_get(bal_after_apply, 0), "current_value", CURRENCY_CNY);
    char bal_apply_s[64] = {0};
    money_to_string(bal_apply_m, bal_apply_s, sizeof(bal_apply_s));
    assert(strcmp(bal_apply_s, "7133456.79") == 0);
    csilk_json_free(bal_after_apply);

    /* Mutate historical rate after apply: reversal must still use stamped 7.12345679 */
    assert(csilk_db_exec(pool,
                         "UPDATE exchange_rate_history SET rate = '8.50000000' "
                         "WHERE target_currency = 'USD' AND rate_date = '2026-03-01'") == 0);
    assert(ledger_reverse_tx(pool, 1, fx_tx.id) == 0);

    csilk_json_t* bal_after_rev = csilk_db_query_param_json(
        pool,
        "SELECT CAST(current_value AS TEXT) AS current_value FROM assets WHERE id=?",
        (const char*[]){cny_fx_aid_buf, NULL});
    assert(bal_after_rev && csilk_json_array_size(bal_after_rev) == 1);
    money_t bal_rev_m = db_get_money(
        csilk_json_array_get(bal_after_rev, 0), "current_value", CURRENCY_CNY);
    char bal_rev_s[64] = {0};
    money_to_string(bal_rev_m, bal_rev_s, sizeof(bal_rev_s));
    assert(strcmp(bal_rev_s, "10000.00") == 0);
    csilk_json_free(bal_after_rev);

    unlink(db_file);

    printf("PASS: test_financial_precision_edge completed successfully\n");
    return 0;
}
