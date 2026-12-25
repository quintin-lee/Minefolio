/*
 * Coverage-focused tests for src/core/ledger/ledger_engine_reverse.c.
 *
 * Targets branches the wider suite never reaches:
 *   - ledger_reverse_tx argument / ownership guards
 *   - stale fx_rate_to_cny == 1.0 normalization for non-CNY rows
 *   - fee rollback failure aborting the whole reversal
 *   - ledger_reverse_position_fallback buy & sell branches
 *   - fallback asset-type gating (cash asset early return)
 *   - fallback unknown-type rejection
 *   - fee-row skip and linked funding asset rollback
 *   - zero-amount and unknown transaction types
 *
 * The fallback path is reached when ledger_rebuild_position_ex() fails:
 *   (a) the asset is not an investment type (the rebuild rejects it), or
 *   (b) replay is inconsistent — e.g. reversing a buy that backs a later
 *       sell leaves the sell unbacked, so replay fails.
 */

#include "core/ledger/ledger_engine.h"
#include "core/ledger/ledger_internal.h"
#include "test_db_setup.h"
#include "common/balance.h"
#include "common/db.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static csilk_db_pool_t*
init_test_db(const char* db_path)
{
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_ledger_reverse_cov_secret_32b", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);
    return pool;
}

static double
query_double(csilk_db_pool_t* pool, const char* sql)
{
    csilk_json_t* rows = csilk_db_query_json(pool, sql);
    assert(rows != NULL);
    assert(csilk_json_array_size(rows) > 0);
    double v = db_get_num(csilk_json_array_get(rows, 0), "v");
    csilk_json_free(rows);
    return v;
}

static int64_t
last_tx_id(csilk_db_pool_t* pool)
{
    csilk_json_t* rows =
        csilk_db_query_json(pool, "SELECT id AS v FROM transactions ORDER BY id DESC LIMIT 1");
    assert(rows != NULL);
    assert(csilk_json_array_size(rows) > 0);
    int64_t id = (int64_t)db_get_int(csilk_json_array_get(rows, 0), "v");
    csilk_json_free(rows);
    return id;
}

static void
seed_base(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(
               pool,
               "INSERT INTO users (id, username, password) VALUES "
               "(1, 'tester', 'hash123'), (2, 'other', 'hash456')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO categories (id, user_id, name, type, asset_type) VALUES "
               "(10, 1, 'Cash', 'expense', 'cash'), "
               "(20, 1, 'Stock', 'expense', 'stock')") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, name, currency, current_value, "
               "quantity, cost_basis, net_value) VALUES "
               "(101, 1, 10, 'Wallet', 'CNY', 100000.0, 0, 0, 0), "
               "(102, 1, 10, 'Fee Wallet', 'CNY', 100000.0, 0, 0, 0), "
               "(201, 1, 20, 'USD Stock', 'USD', 0, 0, 0, 0), "
               "(202, 1, 20, 'CNY Stock', 'CNY', 0, 0, 0, 0)") == 0);
}

static void
reset_assets(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(
               pool,
               "UPDATE assets SET quantity='0', cost_basis='0', current_value='0', net_value='0' "
               "WHERE id IN (201, 202)") == 0);
}

static void
purge_position_txs(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(
               pool,
               "DELETE FROM transactions WHERE asset_id IN (201, 202)") == 0);
}

static void
pin_usd_rate(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(
               pool,
               "INSERT INTO exchange_rates (base_currency, target_currency, rate, manual) "
               "VALUES ('USD', 'CNY', 10.000000, 1) "
               "ON CONFLICT(base_currency, target_currency) DO UPDATE SET rate=10.0, manual=1") == 0);
}

static void
unpin_usd_rate(csilk_db_pool_t* pool)
{
    assert(csilk_db_exec(
               pool,
               "UPDATE exchange_rates SET rate=7.24, manual=0 "
               "WHERE base_currency='USD' AND target_currency='CNY'") == 0);
}

/* ------------------------------------------------------------------ */
/* 1. ledger_reverse_tx argument & ownership guards                    */
/* ------------------------------------------------------------------ */

static void
test_reverse_tx_guards(csilk_db_pool_t* pool)
{
    printf("  1. Testing ledger_reverse_tx guards...\n");

    assert(ledger_reverse_tx(NULL, 1, 1) == -1);
    assert(ledger_reverse_tx(pool, 0, 1) == -1);
    assert(ledger_reverse_tx(pool, -1, 1) == -1);
    assert(ledger_reverse_tx(pool, 1, 0) == -1);
    assert(ledger_reverse_tx(pool, 1, -3) == -1);

    /* tx doesn't exist -> rollback & -1 */
    assert(ledger_reverse_tx(pool, 1, 999999) == -1);

    /* position event whose asset does not resolve -> rollback & -1.
     * Seed the asset, insert the tx, then delete the asset (FK off) so the
     * owner-resolution step fails deterministically. */
    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, name, currency, current_value, "
               "quantity, cost_basis, net_value) "
               "VALUES (199, 1, 20, 'Ghost Stock', 'CNY', 0, 0, 0, 0)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 199, 20, 'buy', '100.00', '0.00', '10.00', '10.00', "
               "'CNY', '2026-01-01 10:00:00')") == 0);
    int64_t ghost_tx = last_tx_id(pool);
    (void)csilk_db_exec(pool, "PRAGMA foreign_keys=OFF");
    assert(csilk_db_exec(pool, "DELETE FROM assets WHERE id=199") == 0);
    (void)csilk_db_exec(pool, "PRAGMA foreign_keys=ON");
    assert(ledger_reverse_tx(pool, 1, ghost_tx) == -1);
    assert(csilk_db_exec(pool, "DELETE FROM transactions WHERE asset_id=199") == 0);

    /* another user cannot reverse a tx belonging to user 1 */
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'buy', '100.00', '0.00', '10.00', '10.00', "
               "'CNY', '2026-01-01 10:00:00')") == 0);
    int64_t owned = last_tx_id(pool);
    assert(ledger_reverse_tx(pool, 2, owned) == -1);
    purge_position_txs(pool);
}

/* ------------------------------------------------------------------ */
/* 2. Stale fx_rate_to_cny == 1.0 normalization for non-CNY rows       */
/* ------------------------------------------------------------------ */

static void
test_stale_fx_normalization(csilk_db_pool_t* pool)
{
    printf("  2. Testing stale fx_rate_to_cny=1.0 normalization...\n");

    pin_usd_rate(pool);
    double before = query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101");

    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "fx_rate_to_cny, transaction_date) "
               "VALUES ('expense', 1, 101, 10, 'deposit', '100.00', '0.00', '0.00', '0.00', "
               "'USD', 1.0, '2026-02-01 10:00:00')") == 0);
    assert(ledger_reverse_tx(pool, 1, last_tx_id(pool)) == 0);

    /* deposit reverses by -amount; stale 1.0 cleared -> USD->CNY 10 => 1000 CNY */
    double after = query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101");
    assert(fabs((before - after) - 1000.0) < 1e-4);

    unpin_usd_rate(pool);
    assert(csilk_db_exec(pool, "DELETE FROM transactions WHERE asset_id=101") == 0);
}

/* ------------------------------------------------------------------ */
/* 3. Fee child rollback failure aborts the reversal                   */
/* ------------------------------------------------------------------ */

static void
test_fee_child_failure(csilk_db_pool_t* pool)
{
    printf("  3. Testing fee child rollback failure...\n");

    double wallet_before = query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101");
    double stock_before  = query_double(pool, "SELECT current_value AS v FROM assets WHERE id=202");

    assert(csilk_db_exec(
               pool,
               "INSERT INTO assets (id, user_id, category_id, name, currency, current_value, "
               "quantity, cost_basis, net_value) "
               "VALUES (198, 1, 20, 'Fee Child Stock', 'CNY', 0, 0, 0, 0)") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'buy', '100.00', '1.00', '10.00', '10.00', "
               "'CNY', '2026-01-02 10:00:00')") == 0);
    int64_t parent = last_tx_id(pool);

    char sql[1024];
    snprintf(sql,
             sizeof(sql),
             "INSERT INTO transactions (source_type, user_id, asset_id, linked_asset_id, "
             "parent_tx_id, category_id, transaction_type, amount, fee, price_per_unit, "
             "quantity, currency, transaction_date) "
             "VALUES ('expense', 1, 198, 197, %lld, 10, 'fee', '5.00', '0.00', '0.00', '0.00', "
             "'CNY', '2026-01-02 10:00:01')",
             (long long)parent);
    (void)csilk_db_exec(pool, "PRAGMA foreign_keys=OFF");
    assert(csilk_db_exec(pool, sql) == 0);
    assert(csilk_db_exec(pool, "DELETE FROM assets WHERE id=198") == 0);
    (void)csilk_db_exec(pool, "PRAGMA foreign_keys=ON");

    assert(ledger_reverse_tx(pool, 1, parent) == -1);
    assert(fabs(query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101") -
                wallet_before) < 1e-6);
    assert(fabs(query_double(pool, "SELECT current_value AS v FROM assets WHERE id=202") -
                stock_before) < 1e-6);

    snprintf(sql, sizeof(sql), "DELETE FROM transactions WHERE parent_tx_id=%lld",
             (long long)parent);
    assert(csilk_db_exec(pool, sql) == 0);
    purge_position_txs(pool);
}

/* ------------------------------------------------------------------ */
/* 4. Fallback sell branch (with FX table lookup)                      */
/* ------------------------------------------------------------------ */

static void
test_fallback_sell(csilk_db_pool_t* pool)
{
    printf("  4. Testing fallback sell branch...\n");

    /* Asset 201 (USD stock) starts at qty 0 / cost 0. Two unbacked sells are
     * inserted; reversing the first leaves the second unbacked so replay
     * fails and the fallback runs.
     *
     * The tx currency is CNY, hence cur == CNY: amount/price take the
     * no-conversion branch, but the FX table lookup for the asset currency is
     * still exercised through balance_convert_price_fx_at_dec.
     * sell branch with old_qty == 0:
     *   restored_cost = price(10) * qty(10) = 100 CNY
     *   new_qty = 10, new_cost = 100, delta = 100 (current_value picks it up)
     */
    pin_usd_rate(pool);
    reset_assets(pool);

    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, linked_asset_id, "
               "category_id, transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "fx_rate_to_cny, transaction_date) "
               "VALUES ('expense', 1, 201, 101, 20, 'sell', '100.00', '0.00', '10.00', '10.00', "
               "'CNY', 0, '2026-03-01 10:00:00')") == 0);
    int64_t tx1 = last_tx_id(pool);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, linked_asset_id, "
               "category_id, transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "fx_rate_to_cny, transaction_date) "
               "VALUES ('expense', 1, 201, 101, 20, 'sell', '100.00', '0.00', '10.00', '10.00', "
               "'CNY', 0, '2026-03-02 10:00:00')") == 0);

    assert(ledger_reverse_tx(pool, 1, tx1) == 0);

    double cost = query_double(pool, "SELECT cost_basis AS v FROM assets WHERE id=201");
    double qty  = query_double(pool, "SELECT quantity AS v FROM assets WHERE id=201");
    assert(fabs(cost - 100.0) < 1e-4);
    assert(fabs(qty - 10.0) < 1e-6);

    purge_position_txs(pool);
    unpin_usd_rate(pool);
    reset_assets(pool);
}

/* ------------------------------------------------------------------ */
/* 5. Fallback asset-type gating (cash asset early return)             */
/* ------------------------------------------------------------------ */

static void
test_fallback_type_gating(csilk_db_pool_t* pool)
{
    printf("  5. Testing fallback asset-type gating (cash asset)...\n");

    double wallet_before = query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101");
    double qty_before    = query_double(pool, "SELECT quantity AS v FROM assets WHERE id=101");

    /* A buy event on a cash asset: ledger_rebuild_position_ex rejects the
     * non-investment asset (returns -1), so reverse_tx enters the fallback.
     * The fallback checks asset_type and returns 0 early without touching
     * quantity/cost_basis or the position delta. */
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 101, 10, 'buy', '50.00', '0.00', '5.00', '10.00', "
               "'CNY', '2026-04-01 10:00:00')") == 0);
    assert(ledger_reverse_tx(pool, 1, last_tx_id(pool)) == 0);

    assert(fabs(query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101") -
                wallet_before) < 1e-6);
    assert(fabs(query_double(pool, "SELECT quantity AS v FROM assets WHERE id=101") - qty_before) <
           1e-6);

    assert(csilk_db_exec(pool, "DELETE FROM transactions WHERE asset_id=101") == 0);
}

/* ------------------------------------------------------------------ */
/* 6. Fallback unknown-type rejection                                  */
/* ------------------------------------------------------------------ */

static void
test_fallback_unknown_type(csilk_db_pool_t* pool)
{
    printf("  6. Testing fallback unknown transaction type...\n");

    /* Two split rows on the same stock: one is reversed, the other remains
     * and fails replay (split needs a positive holding, which never exists
     * because the buy was reversed/absent), pushing us into the fallback.
     * The fallback only knows buy/sell, so it rejects the type with -1. */
    reset_assets(pool);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'split', '0.00', '0.00', '0.00', '2.00', 'CNY', "
               "'2026-05-01 10:00:00')") == 0);
    int64_t split_tx = last_tx_id(pool);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'split', '0.00', '0.00', '0.00', '2.00', 'CNY', "
               "'2026-05-01 11:00:00')") == 0);

    assert(ledger_reverse_tx(pool, 1, split_tx) == -1);

    purge_position_txs(pool);
    reset_assets(pool);
}

/* ------------------------------------------------------------------ */
/* 7. Fee row skip + linked funding asset rollback                     */
/* ------------------------------------------------------------------ */

static void
test_fee_row_and_linked_rollback(csilk_db_pool_t* pool)
{
    printf("  7. Testing fee row skip and linked funding rollback...\n");

    reset_assets(pool);
    double wallet = query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101");
    double stock  = query_double(pool, "SELECT current_value AS v FROM assets WHERE id=202");

    /* standalone fee row with linked_asset_id > 0: the asset side is skipped,
     * the linked wallet is credited back. */
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, linked_asset_id, "
               "category_id, transaction_type, amount, fee, price_per_unit, quantity, "
               "currency, transaction_date) "
               "VALUES ('expense', 1, 202, 101, 10, 'fee', '20.00', '0.00', '0.00', '0.00', "
               "'CNY', '2026-06-01 10:00:00')") == 0);
    assert(ledger_reverse_tx(pool, 1, last_tx_id(pool)) == 0);
    assert(fabs(query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101") -
                (wallet + 20.0)) < 1e-4);
    assert(fabs(query_double(pool, "SELECT current_value AS v FROM assets WHERE id=202") - stock) <
           1e-6);
    purge_position_txs(pool);
    reset_assets(pool);
}

/* ------------------------------------------------------------------ */
/* 8. Zero-amount & unknown transaction types                          */
/* ------------------------------------------------------------------ */

static void
test_non_position_misc(csilk_db_pool_t* pool)
{
    printf("  8. Testing zero-amount and unknown transaction types...\n");

    double wallet = query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101");

    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 101, 10, 'adjustment', '0.00', '0.00', '0.00', '0.00', "
               "'CNY', '2026-07-01 10:00:00')") == 0);
    assert(ledger_reverse_tx(pool, 1, last_tx_id(pool)) == 0);
    assert(fabs(query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101") -
                wallet) < 1e-6);

    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 101, 10, 'mystery_event', '42.00', '0.00', '0.00', '0.00', "
               "'CNY', '2026-07-02 10:00:00')") == 0);
    assert(ledger_reverse_tx(pool, 1, last_tx_id(pool)) == 0);
    assert(fabs(query_double(pool, "SELECT current_value AS v FROM assets WHERE id=101") -
                wallet) < 1e-6);

    assert(csilk_db_exec(pool, "DELETE FROM transactions WHERE asset_id=101") == 0);
}

/* ------------------------------------------------------------------ */
/* 9. Fallback buy branch (both sub-branches)                          */
/* ------------------------------------------------------------------ */

static void
test_fallback_buy(csilk_db_pool_t* pool)
{
    printf("  9. Testing fallback buy branch...\n");

    /* 9a. old_qty 0 <= qty 3 and old_cost 0 <= total 32: both clamp to 0. */
    reset_assets(pool);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'buy', '30.00', '2.00', '10.00', '3.00', 'CNY', "
               "'2026-08-02 10:00:00')") == 0);
    int64_t buy_tx = last_tx_id(pool);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'sell', '50.00', '0.00', '10.00', '5.00', 'CNY', "
               "'2026-08-03 10:00:00')") == 0);

    assert(ledger_reverse_tx(pool, 1, buy_tx) == 0);
    assert(fabs(query_double(pool, "SELECT quantity AS v FROM assets WHERE id=202")) < 1e-6);
    assert(fabs(query_double(pool, "SELECT cost_basis AS v FROM assets WHERE id=202")) < 1e-4);

    purge_position_txs(pool);
    reset_assets(pool);

    /* 9b. old_qty > qty and old_cost > total_paid: both subtract. We seed the
     * stock with qty 50 / cost 500 / net 10, sowe must get the rebuild to fail
     * (unbacked sell left behind), then settle on the subtract branches.
     */
    assert(csilk_db_exec(
               pool,
               "UPDATE assets SET quantity='50', cost_basis='500', current_value='500', "
               "net_value='10' WHERE id=202") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'buy', '30.00', '2.00', '10.00', '3.00', 'CNY', "
               "'2026-08-04 10:00:00')") == 0);
    int64_t buy_tx2 = last_tx_id(pool);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'sell', '50.00', '0.00', '10.00', '5.00', 'CNY', "
               "'2026-08-05 10:00:00')") == 0);
    assert(ledger_reverse_tx(pool, 1, buy_tx2) == 0);
    assert(fabs(query_double(pool, "SELECT quantity AS v FROM assets WHERE id=202") - 47.0) < 1e-6);
    assert(fabs(query_double(pool, "SELECT cost_basis AS v FROM assets WHERE id=202") - 468.0) <
           1e-4);

    purge_position_txs(pool);
    reset_assets(pool);
}

/* ------------------------------------------------------------------ */
/* 10. Fallback sell branch with a non-zero old quantity (ratio path)   */
/* ------------------------------------------------------------------ */

static void
test_fallback_sell_ratio(csilk_db_pool_t* pool)
{
    printf("  10. Testing fallback sell ratio branch...\n");

    /* Seed stock 202 with qty 40 / cost 400 / net 10. Reverse a sell of 10
     * while a second unbacked sell remains so replay fails -> fallback sell
     * branch with old_qty > 0 uses the ratio cost-restore path. */
    reset_assets(pool);
    assert(csilk_db_exec(
               pool,
               "UPDATE assets SET quantity='40', cost_basis='400', current_value='400', "
               "net_value='10' WHERE id=202") == 0);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'sell', '100.00', '0.00', '10.00', '10.00', 'CNY', "
               "'2026-08-06 10:00:00')") == 0);
    int64_t sell_tx = last_tx_id(pool);
    assert(csilk_db_exec(
               pool,
               "INSERT INTO transactions (source_type, user_id, asset_id, category_id, "
               "transaction_type, amount, fee, price_per_unit, quantity, currency, "
               "transaction_date) "
               "VALUES ('expense', 1, 202, 20, 'sell', '100.00', '0.00', '10.00', '50.00', 'CNY', "
               "'2026-08-07 10:00:00')") == 0);

    assert(ledger_reverse_tx(pool, 1, sell_tx) == 0);
    /* qty 40 -> 50; restored cost = old_cost(400) * (10/40) = 100 -> 500 */
    assert(fabs(query_double(pool, "SELECT quantity AS v FROM assets WHERE id=202") - 50.0) < 1e-6);
    assert(fabs(query_double(pool, "SELECT cost_basis AS v FROM assets WHERE id=202") - 500.0) <
           1e-4);

    purge_position_txs(pool);
    reset_assets(pool);
}

int
main(void)
{
    printf("=== Running Unit Test: Ledger Reverse Coverage ===\n");
    ledger_register_balance_hooks();

    csilk_db_pool_t* pool = init_test_db("/tmp/test_ledger_reverse_cov.db");
    seed_base(pool);

    test_reverse_tx_guards(pool);
    test_stale_fx_normalization(pool);
    test_fee_child_failure(pool);
    test_fallback_sell(pool);
    test_fallback_type_gating(pool);
    test_fallback_unknown_type(pool);
    test_fee_row_and_linked_rollback(pool);
    test_non_position_misc(pool);
    test_fallback_buy(pool);
    test_fallback_sell_ratio(pool);

    printf("✓ All ledger reverse coverage tests passed!\n");
    return 0;
}
