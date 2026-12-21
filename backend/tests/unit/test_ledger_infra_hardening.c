#include "core/ledger/ledger_engine.h"
#include "core/ledger/ledger_internal.h"
#include "core/financial/amortization.h"
#include "core/financial/decimal.h"
#include "core/financial/money.h"
#include "core/financial/price.h"
#include "core/financial/quantity.h"
#include "common/balance.h"
#include "common/db.h"
#include "common/tx_types.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "infrastructure/repositories/transaction_lot_repo_impl.h"
#include "services/market/exchange_rate_service.h"
#include "test_db_setup.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_sentinel_dec_called = 0;

static int
sentinel_get_fx_to_cny_dec(const char* currency, decimal_t* out_rate)
{
    g_sentinel_dec_called++;
    if (currency && strcmp(currency, "USD") == 0) {
        return decimal_from_string("7.25000000", out_rate) == DECIMAL_OK ? 0 : -1;
    }
    return decimal_from_string("1.00000000", out_rate) == DECIMAL_OK ? 0 : -1;
}

static void
assert_dec_eq(decimal_t d, const char* expected)
{
    decimal_t exp_d;
    assert(decimal_from_string(expected, &exp_d) == DECIMAL_OK);
    if (decimal_cmp(d, exp_d) != 0) {
        char buf[64];
        decimal_to_string(d, buf, sizeof(buf));
        fprintf(stderr, "decimal mismatch: got '%s', expected '%s'\n", buf, expected);
    }
    assert(decimal_cmp(d, exp_d) == 0);
}

static void
test_decimal_scientific_and_scale_safety(csilk_db_pool_t* pool)
{
    printf("  1. Testing decimal_from_string scientific notation & scale bounds...\n");
    decimal_t d;

    assert(decimal_from_string("5e-05", &d) == DECIMAL_OK);
    assert_dec_eq(d, "0.00005");

    assert(decimal_from_string("1.0e-05", &d) == DECIMAL_OK);
    assert_dec_eq(d, "0.00001");

    assert(decimal_from_string("-1.25E+3", &d) == DECIMAL_OK);
    assert_dec_eq(d, "-1250");

    assert(decimal_from_string("1.23e-18", &d) == DECIMAL_OK);
    assert_dec_eq(d, "0.000000000000000001");

    assert(decimal_from_string("0e-5", &d) == DECIMAL_OK);
    assert(decimal_is_zero(d));

    /* Malformed exponent inputs fail cleanly */
    assert(decimal_from_string("1e", &d) == DECIMAL_ERR_PARSE);
    assert(decimal_is_zero(d));
    assert(decimal_from_string("1e-2x", &d) == DECIMAL_ERR_PARSE);
    assert(decimal_is_zero(d));
    assert(decimal_from_string("1e-5abc", &d) == DECIMAL_ERR_PARSE);
    assert(decimal_is_zero(d));

    /* Overflow zeros *out */
    d = decimal_one();
    assert(decimal_from_string("1e45", &d) == DECIMAL_ERR_OVERFLOW);
    assert(decimal_is_zero(d));

    /* Out-of-range d.scale in decimal_to_string_fixed must not smash stack */
    decimal_t corrupt = decimal_from_int(123);
    corrupt.scale = 99;
    char      sbuf[32];
    int       wn = decimal_to_string_fixed(corrupt, 2, sbuf, sizeof(sbuf));
    assert(wn > 0 && strcmp(sbuf, "0") == 0);

    /* Round-trip SQLite REAL scientific notation CAST(... AS TEXT) via db_get_decimal() */
    csilk_json_t* r = csilk_db_query_json(
        pool, "SELECT CAST(CAST(0.00005 AS REAL) AS TEXT) AS q");
    assert(r && csilk_json_array_size(r) == 1);
    decimal_t db_q = db_get_decimal(csilk_json_array_get(r, 0), "q");
    csilk_json_free(r);
    assert_dec_eq(db_q, "0.00005");
}

static void
test_balance_dec_hook_registration(csilk_db_pool_t* pool)
{
    printf("  2. Testing balance_register_hooks fixed-point *_dec hook invocation...\n");
    mf_balance_hooks_t h = {
        .get_fx_to_cny_dec = sentinel_get_fx_to_cny_dec,
    };
    g_sentinel_dec_called = 0;
    balance_register_hooks(&h);

    money_t usd_amt, cny_out;
    assert(money_from_string("100.00", CURRENCY_USD, &usd_amt) == DECIMAL_OK);
    assert(balance_convert_money_fx_checked(
               pool, usd_amt, CURRENCY_CNY, decimal_zero(), NULL, &cny_out) == 0);
    assert(g_sentinel_dec_called > 0);
    assert_dec_eq(cny_out.amount, "725.00");

    /* Restore production hooks */
    balance_register_hooks(NULL);
    ledger_register_balance_hooks();
}

static void
test_cross_currency_avg_fifo_and_rounding_rebuild(csilk_db_pool_t* pool)
{
    printf("  3. Testing cross-currency AVG/FIFO + broker rounding rebuild consistency...\n");
    int64_t user_id = 1;

    /* Seed USD->CNY historical FX = 7.20 */
    assert(csilk_db_exec(pool,
                         "INSERT OR REPLACE INTO exchange_rate_history "
                         "(base_currency, target_currency, rate, rate_date) "
                         "VALUES ('CNY', 'USD', 7.20, '2026-08-01')") == 0);
    exchange_rate_set("USD", 7.20);

    /* Asset 501: USD stock (AVG) + Asset 502: USD stock (FIFO) + Asset 503: CNY rounding */
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, ledger_id, category_id, name, currency, "
               "current_value, quantity, cost_basis, net_value, cost_method) VALUES "
               "(500, 1, 1, 10, 'CNY Wallet', 'CNY', 200000.0, 0, 0, 0, 'weighted_average'), "
               "(501, 1, 1, 20, 'USD Avg Stock', 'USD', 0, 0, 0, 0, 'weighted_average'), "
               "(502, 1, 1, 20, 'USD Fifo Stock', 'USD', 0, 0, 0, 0, 'fifo'), "
               "(503, 1, 1, 20, 'Rounding Stock', 'CNY', 0, 0, 0, 0, 'weighted_average')") == 0);

    /* Buy USD Stock AVG using CNY amount: 720 CNY (= 100 USD) for 10 shares @ 72 CNY (= 10 USD) */
    money_t    cny_720, cny_fee0;
    price_t    cny_72;
    quantity_t q10;
    assert(money_from_string("720.00", CURRENCY_CNY, &cny_720) == DECIMAL_OK);
    assert(money_from_string("0.00", CURRENCY_CNY, &cny_fee0) == DECIMAL_OK);
    assert(price_from_string("72.00", CURRENCY_CNY, &cny_72) == DECIMAL_OK);
    assert(quantity_from_string("10.00000000", &q10) == DECIMAL_OK);

    ledger_tx_t tx_avg = {.user_id = user_id,
                          .ledger_id = 1,
                          .asset_id = 501,
                          .linked_asset_id = 500,
                          .category_id = 20,
                          .type = LEDGER_TX_BUY,
                          .type_str = "buy",
                          .amount = cny_720,
                          .price = cny_72,
                          .quantity = q10,
                          .fee = cny_fee0,
                          .tx_date = "2026-08-01 10:00:00",
                          .note = "Cross currency AVG"};
    assert(ledger_apply_tx(pool, &tx_avg) == 0);

    /* Read live state immediately after ledger_apply_tx and verify live == rebuild */
    csilk_json_t* live501 = csilk_db_query_json(
        pool,
        "SELECT CAST(quantity AS TEXT) AS q, CAST(cost_basis AS TEXT) AS cb, "
        "CAST(net_value AS TEXT) AS nv, CAST(current_value AS TEXT) AS cv "
        "FROM assets WHERE id=501");
    assert(live501 && csilk_json_array_size(live501) == 1);
    const csilk_json_t* l501 = csilk_json_array_get(live501, 0);

    ledger_position_state_t avg_reb;
    assert(ledger_rebuild_position(pool, user_id, 501, &avg_reb) == 0);
    assert_dec_eq(avg_reb.quantity.units, "10.00000000");
    assert_dec_eq(avg_reb.cost_basis.amount, "100.00");
    assert_dec_eq(avg_reb.net_value.unit_price, "10.00000008");
    assert_dec_eq(avg_reb.current_value.amount, "100.00");
    assert(decimal_cmp(db_get_decimal(l501, "q"), avg_reb.quantity.units) == 0);
    assert(decimal_cmp(db_get_decimal(l501, "cb"), avg_reb.cost_basis.amount) == 0);
    assert(decimal_cmp(db_get_decimal(l501, "nv"), avg_reb.net_value.unit_price) == 0);
    assert(decimal_cmp(db_get_decimal(l501, "cv"), avg_reb.current_value.amount) == 0);
    csilk_json_free(live501);

    /* Cross-currency FIFO lot must store cost_per_unit in asset currency (USD 10.00, not CNY 72.00) */
    ledger_tx_t tx_fifo = tx_avg;
    tx_fifo.id = 0;
    tx_fifo.asset_id = 502;
    tx_fifo.note = "Cross currency FIFO";
    assert(ledger_apply_tx(pool, &tx_fifo) == 0);

    csilk_json_t* lots = tx_lots_get_open(pool, user_id, 502);
    assert(lots && csilk_json_array_size(lots) == 1);
    decimal_t cpu = db_get_decimal(csilk_json_array_get(lots, 0), "cost_per_unit");
    csilk_json_free(lots);
    assert_dec_eq(cpu, "10.00000000");

    ledger_position_state_t fifo_reb;
    assert(ledger_rebuild_position(pool, user_id, 502, &fifo_reb) == 0);
    assert_dec_eq(fifo_reb.cost_basis.amount, "100.00");
    assert_dec_eq(fifo_reb.current_value.amount, "100.00");

    /* Broker rounding difference: price=10.00, qty=3 -> 30.00, but amount=30.05, fee=1.00 */
    money_t    amt_3005, fee_1;
    price_t    p_10;
    quantity_t q3;
    assert(money_from_string("30.05", CURRENCY_CNY, &amt_3005) == DECIMAL_OK);
    assert(money_from_string("1.00", CURRENCY_CNY, &fee_1) == DECIMAL_OK);
    assert(price_from_string("10.00", CURRENCY_CNY, &p_10) == DECIMAL_OK);
    assert(quantity_from_string("3.00000000", &q3) == DECIMAL_OK);
    ledger_tx_t tx_rnd = {.user_id = user_id,
                          .ledger_id = 1,
                          .asset_id = 503,
                          .linked_asset_id = 500,
                          .category_id = 20,
                          .type = LEDGER_TX_BUY,
                          .type_str = "buy",
                          .amount = amt_3005,
                          .price = p_10,
                          .quantity = q3,
                          .fee = fee_1,
                          .tx_date = "2026-08-02 10:00:00",
                          .note = "Broker rounding"};
    assert(ledger_apply_tx(pool, &tx_rnd) == 0);
    ledger_position_state_t rnd_reb;
    assert(ledger_rebuild_position(pool, user_id, 503, &rnd_reb) == 0);
    assert_dec_eq(rnd_reb.cost_basis.amount, "31.05");
}

static void
test_backdated_fifo_and_snapshot_same_day(csilk_db_pool_t* pool)
{
    printf("  4. Testing backdated FIFO chronological replay & same-day snapshot checkpoint...\n");
    int64_t user_id = 1;
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, ledger_id, category_id, name, currency, "
               "current_value, quantity, cost_basis, net_value, cost_method) VALUES "
               "(504, 1, 1, 20, 'Chrono FIFO', 'CNY', 0, 0, 0, 0, 'fifo'), "
               "(505, 1, 1, 20, 'Snap Stock', 'CNY', 0, 0, 0, 0, 'weighted_average')") == 0);

    money_t    m2000, m1000, m2500, fee0;
    price_t    p20, p10, p25;
    quantity_t q100;
    assert(money_from_string("2000.00", CURRENCY_CNY, &m2000) == DECIMAL_OK);
    assert(money_from_string("1000.00", CURRENCY_CNY, &m1000) == DECIMAL_OK);
    assert(money_from_string("2500.00", CURRENCY_CNY, &m2500) == DECIMAL_OK);
    assert(money_from_string("0.00", CURRENCY_CNY, &fee0) == DECIMAL_OK);
    assert(price_from_string("20.00", CURRENCY_CNY, &p20) == DECIMAL_OK);
    assert(price_from_string("10.00", CURRENCY_CNY, &p10) == DECIMAL_OK);
    assert(price_from_string("25.00", CURRENCY_CNY, &p25) == DECIMAL_OK);
    assert(quantity_from_string("100.00000000", &q100) == DECIMAL_OK);

    /* Day 2 buy 100 @ 20, Day 3 sell 100 @ 25, then backdated Day 1 buy 100 @ 10 */
    ledger_tx_t b2 = {.user_id = user_id,
                      .ledger_id = 1,
                      .asset_id = 504,
                      .linked_asset_id = 500,
                      .category_id = 20,
                      .type = LEDGER_TX_BUY,
                      .type_str = "buy",
                      .amount = m2000,
                      .price = p20,
                      .quantity = q100,
                      .fee = fee0,
                      .tx_date = "2026-09-02 10:00:00",
                      .note = "Day2 buy"};
    ledger_tx_t s3 = {.user_id = user_id,
                      .ledger_id = 1,
                      .asset_id = 504,
                      .linked_asset_id = 500,
                      .category_id = 20,
                      .type = LEDGER_TX_SELL,
                      .type_str = "sell",
                      .amount = m2500,
                      .price = p25,
                      .quantity = q100,
                      .fee = fee0,
                      .tx_date = "2026-09-03 10:00:00",
                      .note = "Day3 sell"};
    ledger_tx_t b1 = {.user_id = user_id,
                      .ledger_id = 1,
                      .asset_id = 504,
                      .linked_asset_id = 500,
                      .category_id = 20,
                      .type = LEDGER_TX_BUY,
                      .type_str = "buy",
                      .amount = m1000,
                      .price = p10,
                      .quantity = q100,
                      .fee = fee0,
                      .tx_date = "2026-09-01 10:00:00",
                      .note = "Backdated Day1 buy"};
    assert(ledger_apply_tx(pool, &b2) == 0);
    assert(ledger_apply_tx(pool, &s3) == 0);
    assert(ledger_apply_tx(pool, &b1) == 0);

    /* Under FIFO chronological order: Day1 (100 @ 10) is sold on Day3; Day2 (100 @ 20) remains open! */
    csilk_json_t* a504 = csilk_db_query_json(
        pool, "SELECT CAST(quantity AS TEXT) AS q, CAST(cost_basis AS TEXT) AS cb FROM assets WHERE id=504");
    assert(a504 && csilk_json_array_size(a504) == 1);
    assert_dec_eq(db_get_decimal(csilk_json_array_get(a504, 0), "q"), "100.00000000");
    assert_dec_eq(db_get_decimal(csilk_json_array_get(a504, 0), "cb"), "2000.00");
    csilk_json_free(a504);

    csilk_json_t* open_lots = tx_lots_get_open(pool, user_id, 504);
    assert(open_lots && csilk_json_array_size(open_lots) == 1);
    assert(db_get_int(csilk_json_array_get(open_lots, 0), "buy_tx_id") == b2.id);
    csilk_json_free(open_lots);

    /* Same-day snapshot with empty tx_checkpoint_date must NOT double-count same-day timestamped tx */
    ledger_tx_t s505 = {.user_id = user_id,
                        .ledger_id = 1,
                        .asset_id = 505,
                        .linked_asset_id = 500,
                        .category_id = 20,
                        .type = LEDGER_TX_BUY,
                        .type_str = "buy",
                        .amount = m1000,
                        .price = p10,
                        .quantity = q100,
                        .fee = fee0,
                        .tx_date = "2026-09-01 10:00:00",
                        .note = "Same-day buy"};
    assert(ledger_apply_tx(pool, &s505) == 0);

    ledger_position_state_t snap_state = {
        .asset_id = 505,
        .quantity = q100,
        .cost_basis = m1000,
        .net_value = p10,
        .current_value = m1000,
        .realized_pnl = money_zero(CURRENCY_CNY),
    };
    assert(ledger_snapshot_save(
               pool, user_id, 505, "2026-09-01", &snap_state, money_zero(CURRENCY_CNY), "", 0, "[]") ==
           0);
    /* Force empty tx_checkpoint_date to simulate legacy snapshot rows */
    assert(csilk_db_exec(pool, "UPDATE ledger_snapshots SET tx_checkpoint_date='' WHERE asset_id=505") == 0);

    ledger_position_state_t reb505;
    assert(ledger_rebuild_position(pool, user_id, 505, &reb505) == 0);
    assert_dec_eq(reb505.quantity.units, "100.00000000");
    assert_dec_eq(reb505.cost_basis.amount, "1000.00");
}

static void
test_tx_types_amort_and_corp_fallback(csilk_db_pool_t* pool)
{
    printf("  5. Testing tx_types completeness, amortization heap path, and reverse fallback...\n");
    const char* required_types[] = {"withdraw", "expense", "dividend", "tax", "adjustment"};
    for (size_t i = 0; i < sizeof(required_types) / sizeof(required_types[0]); i++) {
        assert(tx_type_lookup(required_types[i]) != NULL);
    }

    /* Amortization heap allocation path inside mf_amort_calc_period */
    mf_amort_params_t ap = {.method = MF_AMORT_EQUAL_INSTALLMENT,
                            .total_periods = 12,
                            .start_date = "2026-01-15",
                            .frequency = "monthly",
                            .day_of_period = 15};
    assert(money_from_string("12000.00", CURRENCY_CNY, &ap.principal) == DECIMAL_OK);
    assert(decimal_from_string("4.80", &ap.annual_rate_pct) == DECIMAL_OK);
    mf_amort_period_t out_p;
    assert(mf_amort_calc_period(&ap, 3, money_zero(CURRENCY_CNY), 0, &out_p) == 0);
    assert(out_p.period_no == 3);

    /* Unbacked split followed by sell forces fallback -> must return -1 cleanly without UB */
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, ledger_id, category_id, name, currency, "
               "current_value, quantity, cost_basis, net_value) VALUES "
               "(506, 1, 1, 20, 'Broken Split', 'CNY', 0, 0, 0, 0)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (id, user_id, ledger_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, transaction_date) "
               "VALUES "
               "(9601, 1, 1, 506, 20, 'split', '0', '0', '0', '2.0', 'CNY', '2026-09-01 10:00:00'), "
               "(9602, 1, 1, 506, 20, 'sell', '100', '0', '10', '10', 'CNY', '2026-09-02 10:00:00')") ==
           0);
    assert(ledger_reverse_tx(pool, 1, 9601) < 0);
}

int
main(void)
{
    printf("=== Running Unit Test: Phase 1 Ledger Infra Hardening ===\n");
    ledger_register_balance_hooks();

    const char* db_file = "/tmp/test_ledger_infra_hardening.db";
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_file, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_ledger_hardening_secret_32bytes", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_file);
    assert(pool != NULL);

    assert(csilk_db_exec(pool, "INSERT INTO users (id, username, password) VALUES (1, 'tester', 'hash')") == 0);
    assert(csilk_db_exec(pool,
                         "INSERT INTO categories (id, user_id, name, type, asset_type) VALUES "
                         "(10, 1, 'Cash', 'expense', 'cash'), "
                         "(20, 1, 'Stock', 'expense', 'stock')") == 0);

    test_decimal_scientific_and_scale_safety(pool);
    test_balance_dec_hook_registration(pool);
    test_cross_currency_avg_fifo_and_rounding_rebuild(pool);
    test_backdated_fifo_and_snapshot_same_day(pool);
    test_tx_types_amort_and_corp_fallback(pool);

    unlink(db_file);
    printf("🎉 ALL PHASE 1 INFRA HARDENING TESTS PASSED!\n");
    return 0;
}
