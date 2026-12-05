#include "core/ledger/ledger_engine.h"
#include "core/ledger/ledger_internal.h"
#include "test_db_setup.h"
#include "common/balance.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Covers the two ledger entry points the wider suite reaches only through their
 * `_dated` variants or not at all:
 *   - ledger_internal_asset_is_fifo  (cost-method probe used by lot creation)
 *   - ledger_reverse_expense         (today-dated convenience wrapper)
 */

static void
init_test_db(const char* db_path)
{
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_ledger_fifo_reverse_jwt_secret_32b", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);
}

static double
asset_value(csilk_db_pool_t* pool, const char* asset_id)
{
    csilk_json_t* rows =
        csilk_db_query_param_json(pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){asset_id, NULL});
    assert(rows != NULL);
    assert(csilk_json_array_size(rows) > 0);
    double v = db_get_num(csilk_json_array_get(rows, 0), "current_value");
    csilk_json_free(rows);
    return v;
}

static void
test_asset_is_fifo(csilk_db_pool_t* pool)
{
    printf("  1. Testing ledger_internal_asset_is_fifo cost-method probe...\n");

    /* seed: one weighted_average asset, one fifo asset */
    csilk_db_exec(pool,
                  "INSERT INTO assets (id, user_id, category_id, name, currency, current_value, quantity, "
                  "cost_basis, net_value, cost_method) "
                  "VALUES (301, 1, 20, 'Avg ETF', 'CNY', 0, 0, 0, 0, 'weighted_average')");
    csilk_db_exec(pool,
                  "INSERT INTO assets (id, user_id, category_id, name, currency, current_value, quantity, "
                  "cost_basis, net_value, cost_method) "
                  "VALUES (302, 1, 20, 'Fifo ETF', 'CNY', 0, 0, 0, 0, 'fifo')");

    /* explicit cost_method values are honoured */
    assert(ledger_internal_asset_is_fifo(pool, 1, 301) == false);
    assert(ledger_internal_asset_is_fifo(pool, 1, 302) == true);

    /* NULL pool / non-positive ids are rejected and read as "not fifo" */
    assert(ledger_internal_asset_is_fifo(NULL, 1, 302) == false);
    assert(ledger_internal_asset_is_fifo(pool, 0, 302) == false);
    assert(ledger_internal_asset_is_fifo(pool, 1, 0) == false);
    assert(ledger_internal_asset_is_fifo(pool, 1, -5) == false);

    /* unknown asset resolves to "not fifo" rather than erroring out */
    assert(ledger_internal_asset_is_fifo(pool, 1, 999999) == false);

    /* a caller who is neither owner nor ledger member gets no fifo answer */
    assert(ledger_internal_asset_is_fifo(pool, 4242, 302) == false);

    printf("    ✓ cost-method probe verified.\n");
}

static void
test_reverse_expense(csilk_db_pool_t* pool)
{
    printf("  2. Testing ledger_reverse_expense (today-dated wrapper)...\n");

    /* Wallet starts at 100000 CNY */
    csilk_db_exec(pool,
                  "INSERT INTO assets (id, user_id, category_id, name, currency, current_value, quantity, "
                  "cost_basis, net_value) "
                  "VALUES (101, 1, 10, 'Wallet', 'CNY', 100000.0, 0, 0, 0)");

    money_t amt;
    assert(money_from_double(500.0, CURRENCY_CNY, &amt) == DECIMAL_OK);

    /* reversing an expense gives the money back */
    assert(ledger_reverse_expense(pool, 1, 101, amt, 0, 7001, "Undo dinner") == 0);
    assert(asset_value(pool, "101") == 100500.0);

    /* reversing an income takes the money back out */
    assert(ledger_reverse_expense(pool, 1, 101, amt, 1, 7002, "Undo salary") == 0);
    assert(asset_value(pool, "101") == 100000.0);

    /* invalid arguments are rejected and leave the balance untouched */
    assert(ledger_reverse_expense(NULL, 1, 101, amt, 0, 7003, "no pool") < 0);
    assert(ledger_reverse_expense(pool, 0, 101, amt, 0, 7004, "no user") < 0);
    assert(ledger_reverse_expense(pool, 1, 0, amt, 0, 7005, "no asset") < 0);
    assert(asset_value(pool, "101") == 100000.0);

    /* an unknown asset fails without disturbing the wallet */
    assert(ledger_reverse_expense(pool, 1, 999999, amt, 0, 7006, "missing asset") < 0);
    assert(asset_value(pool, "101") == 100000.0);

    printf("    ✓ expense reversal and argument guards verified.\n");
}

int
main(void)
{
    printf("=== Running Unit Test: Ledger FIFO Probe & Expense Reversal ===\n");
    ledger_register_balance_hooks();

    const char* db_file = "/tmp/test_ledger_fifo_reverse.db";
    init_test_db(db_file);
    csilk_db_pool_t* pool = db_get_pool();

    csilk_db_exec(pool, "INSERT INTO users (id, username, password) VALUES (1, 'tester', 'hash123')");
    csilk_db_exec(pool,
                  "INSERT INTO categories (id, user_id, name, type, asset_type) "
                  "VALUES (10, 1, 'Cash', 'expense', 'cash')");
    csilk_db_exec(pool,
                  "INSERT INTO categories (id, user_id, name, type, asset_type) "
                  "VALUES (20, 1, 'Stock', 'expense', 'stock')");

    test_asset_is_fifo(pool);
    test_reverse_expense(pool);

    printf("✓ All ledger fifo/reverse tests passed successfully!\n");
    return 0;
}
