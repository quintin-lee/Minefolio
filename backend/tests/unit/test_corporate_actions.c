#include "application/account/usecases.h"
#include "application/asset/usecases.h"
#include "application/category/usecases.h"
#include "application/ledger/usecases.h"
#include "application/transaction/usecases.h"
#include "common/balance.h"
#include "common/db.h"
#include "core/financial/decimal.h"
#include "core/ledger/ledger_engine.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/account_repo_impl.h"
#include "infrastructure/repositories/ledger_snapshot_repo_impl.h"
#include "infrastructure/repositories/transaction_lot_repo_impl.h"
#include "test_db_setup.h"
#include "csilk/csilk.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
assert_qty_eq(quantity_t q, const char* expected)
{
    quantity_t exp_q;
    assert(quantity_from_string(expected, &exp_q) == DECIMAL_OK);
    if (quantity_cmp(q, exp_q) != 0) {
        char buf[64];
        quantity_to_string(q, buf, sizeof(buf));
        fprintf(stderr, "quantity mismatch: got '%s', expected '%s'\n", buf, expected);
    }
    assert(quantity_cmp(q, exp_q) == 0);
}

static void
assert_money_eq(money_t m, const char* expected)
{
    money_t exp_m;
    assert(money_from_string(expected, m.currency, &exp_m) == DECIMAL_OK);
    if (money_cmp(m, exp_m) != 0) {
        char buf[64];
        money_to_string(m, buf, sizeof(buf));
        fprintf(stderr, "money mismatch: got '%s', expected '%s'\n", buf, expected);
    }
    assert(money_cmp(m, exp_m) == 0);
}

static void
assert_price_eq(price_t p, const char* expected)
{
    price_t exp_p;
    assert(price_from_string(expected, p.currency, &exp_p) == DECIMAL_OK);
    if (price_cmp(p, exp_p) != 0) {
        char buf[64];
        price_to_string(p, buf, sizeof(buf));
        fprintf(stderr, "price mismatch: got '%s', expected '%s'\n", buf, expected);
    }
    assert(price_cmp(p, exp_p) == 0);
}

static void
fetch_asset_state(csilk_db_pool_t* pool,
                  int64_t          asset_id,
                  quantity_t*      out_qty,
                  money_t*         out_cost,
                  price_t*         out_net,
                  money_t*         out_val)
{
    char aid[32];
    snprintf(aid, sizeof(aid), "%lld", (long long)asset_id);
    csilk_json_t* rows = csilk_db_query_param_json(
        pool,
        "SELECT CAST(quantity AS TEXT) AS quantity, CAST(cost_basis AS TEXT) AS cost_basis, "
        "CAST(net_value AS TEXT) AS net_value, CAST(current_value AS TEXT) AS current_value, "
        "currency FROM assets WHERE id=?",
        (const char*[]){aid, NULL});
    assert(rows && csilk_json_array_size(rows) == 1);
    const csilk_json_t* r = csilk_json_array_get(rows, 0);
    currency_t          cur = currency_from_str(csilk_json_get_string(r, "currency"));
    if (out_qty) {
        *out_qty = db_get_quantity(r, "quantity");
    }
    if (out_cost) {
        *out_cost = db_get_money(r, "cost_basis", cur);
    }
    if (out_net) {
        *out_net = db_get_price(r, "net_value", cur);
    }
    if (out_val) {
        *out_val = db_get_money(r, "current_value", cur);
    }
    csilk_json_free(rows);
}

static void
test_pure_math(void)
{
    printf("  1. Testing pure fixed-point corporate action math...\n");
    quantity_t q0, bonus, drip_q, nq;
    money_t    c0, nc, drip_amt, zero_fee = money_zero(CURRENCY_USD);
    price_t    p0, np, drip_p;
    decimal_t  ratio;

    /* Split 4-for-1: 100 @ cost 10000, net 120 -> 400 @ cost 10000, net 30 */
    assert(quantity_from_string("100", &q0) == DECIMAL_OK);
    assert(money_from_string("10000.00", CURRENCY_USD, &c0) == DECIMAL_OK);
    assert(price_from_string("120.00", CURRENCY_USD, &p0) == DECIMAL_OK);
    assert(decimal_from_string("4", &ratio) == DECIMAL_OK);
    assert(ledger_calc_split_position(q0, c0, p0, ratio, false, &nq, &nc, &np) == 0);
    assert_qty_eq(nq, "400");
    assert_money_eq(nc, "10000.00");
    assert_price_eq(np, "30.00000000");

    /* Invalid split ratio <= 1 or zero qty rejected */
    assert(decimal_from_string("1", &ratio) == DECIMAL_OK);
    assert(ledger_calc_split_position(q0, c0, p0, ratio, false, &nq, &nc, &np) < 0);
    assert(decimal_from_string("4", &ratio) == DECIMAL_OK);
    assert(ledger_calc_split_position(quantity_zero(), c0, p0, ratio, false, &nq, &nc, &np) < 0);

    /* Reverse split 3-for-1 (exact division without 0.33333333 drift): 300 @ 9000, net 10 -> 100 @ 9000, net 30 */
    assert(quantity_from_string("300", &q0) == DECIMAL_OK);
    assert(money_from_string("9000.00", CURRENCY_USD, &c0) == DECIMAL_OK);
    assert(price_from_string("10.00", CURRENCY_USD, &p0) == DECIMAL_OK);
    assert(decimal_from_string("3", &ratio) == DECIMAL_OK);
    assert(ledger_calc_split_position(q0, c0, p0, ratio, true, &nq, &nc, &np) == 0);
    assert_qty_eq(nq, "100");
    assert_money_eq(nc, "9000.00");
    assert_price_eq(np, "30.00");

    /* Stock dividend 10-for-2: 100 @ 10000, net 120, bonus 20 -> 120 @ 10000, net 100 */
    assert(quantity_from_string("100", &q0) == DECIMAL_OK);
    assert(money_from_string("10000.00", CURRENCY_USD, &c0) == DECIMAL_OK);
    assert(price_from_string("120.00", CURRENCY_USD, &p0) == DECIMAL_OK);
    assert(quantity_from_string("20", &bonus) == DECIMAL_OK);
    assert(ledger_calc_stock_dividend_position(q0, c0, p0, bonus, &nq, &nc, &np) == 0);
    assert_qty_eq(nq, "120");
    assert_money_eq(nc, "10000.00");
    assert_price_eq(np, "100.00000000");

    /* DRIP: 100 @ 10000, drip 5 @ 110 (amount 550, fee 0) -> 105 @ 10550 */
    assert(quantity_from_string("5", &drip_q) == DECIMAL_OK);
    assert(price_from_string("110.00", CURRENCY_USD, &drip_p) == DECIMAL_OK);
    assert(money_from_string("550.00", CURRENCY_USD, &drip_amt) == DECIMAL_OK);
    assert(ledger_calc_drip_position(q0, c0, drip_q, drip_p, drip_amt, zero_fee, &nq, &nc) == 0);
    assert_qty_eq(nq, "105");
    assert_money_eq(nc, "10550.00");
    printf("    ✓ Pure math verified.\n");
}

static void
setup_user_and_assets(csilk_db_pool_t* pool,
                      const char*      username,
                      int64_t*         out_uid,
                      int64_t*         out_lid,
                      int64_t*         out_cash_id,
                      int64_t*         out_wa_stock_id,
                      int64_t*         out_fifo_stock_id)
{
    assert(mf_auth_repo_create(pool, username, "hash_pw_123456", out_uid) == 0);
    ledger_usecase_result_t lres = {0};
    create_ledger_cmd_t     lcmd = {.user_id = *out_uid, .name = "Main", .currency = "CNY"};
    *out_lid = ledger_usecase_create(pool, &lcmd, &lres);
    assert(*out_lid > 0);
    account_usecase_seed_default(pool, *out_uid, *out_lid);
    int64_t acc_id = account_find_default(pool, *out_uid, *out_lid);
    assert(acc_id > 0);

    category_usecase_result_t cres = {0};
    int64_t                   cash_cat = 0, stock_cat = 0;
    create_category_cmd_t     c1 = {
            .user_id = *out_uid,
            .ledger_id = *out_lid,
            .name = "Cash",
            .type = "asset",
            .asset_type = "cash",
            .currency = "CNY",
    };
    assert(category_usecase_create(pool, &c1, &cash_cat, &cres) == 0);
    create_category_cmd_t c2 = {
        .user_id = *out_uid,
        .ledger_id = *out_lid,
        .name = "Stock",
        .type = "asset",
        .asset_type = "stock",
        .currency = "CNY",
    };
    assert(category_usecase_create(pool, &c2, &stock_cat, &cres) == 0);

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t     a_cash = {
            .user_id = *out_uid,
            .ledger_id = *out_lid,
            .account_id = acc_id,
            .category_id = cash_cat,
            .name = "Wallet",
            .current_value_str = "50000.00",
            .currency = "CNY",
    };
    assert(asset_usecase_create(pool, &a_cash, &ares) == 0);
    *out_cash_id = ares.id;

    create_asset_cmd_t a_wa = {
        .user_id = *out_uid,
        .ledger_id = *out_lid,
        .account_id = acc_id,
        .category_id = stock_cat,
        .name = "WeightedStock",
        .current_value_str = "0",
        .currency = "CNY",
        .cost_method = "weighted_average",
    };
    assert(asset_usecase_create(pool, &a_wa, &ares) == 0);
    *out_wa_stock_id = ares.id;

    create_asset_cmd_t a_fifo = {
        .user_id = *out_uid,
        .ledger_id = *out_lid,
        .account_id = acc_id,
        .category_id = stock_cat,
        .name = "FifoStock",
        .current_value_str = "0",
        .currency = "CNY",
        .cost_method = "fifo",
    };
    assert(asset_usecase_create(pool, &a_fifo, &ares) == 0);
    *out_fifo_stock_id = ares.id;
}

static void
test_weighted_average_e2e_and_rebuild(csilk_db_pool_t* pool,
                                      int64_t          uid,
                                      int64_t          lid,
                                      int64_t          cash_id,
                                      int64_t          stock_id)
{
    printf("  2. Testing weighted-average corporate actions + rebuild + reverse...\n");
    tx_usecase_result_t tres = {0};

    /* Buy 100 @ 100.00 = 10000.00 */
    create_tx_cmd_t buy_cmd = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = stock_id,
        .linked_asset_id = cash_id,
        .type = "buy",
        .amount_str = "10000.00",
        .price_str = "100.00",
        .quantity_str = "100",
        .fee_str = "0",
        .currency = "CNY",
        .date = "2026-01-10 10:00:00",
    };
    assert(tx_usecase_create(pool, &buy_cmd, &tres) == 0);

    /* Split 4-for-1 (amount=0) -> 400 shares, cost 10000, net 25 */
    create_tx_cmd_t split_cmd = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = stock_id,
        .linked_asset_id = cash_id, /* should be ignored/cleared */
        .type = "split",
        .amount_str = "0",
        .quantity_str = "4",
        .currency = "CNY",
        .date = "2026-02-01 10:00:00",
    };
    assert(tx_usecase_create(pool, &split_cmd, &tres) == 0);
    int64_t split_tx_id = tres.created_id;

    /* Cash unchanged after split (50000 - 10000 = 40000) */
    money_t cash_val;
    fetch_asset_state(pool, cash_id, NULL, NULL, NULL, &cash_val);
    assert_money_eq(cash_val, "40000.00");

    /* Stock dividend +100 -> 500 shares, cost 10000, net 20 */
    create_tx_cmd_t bonus_cmd = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = stock_id,
        .type = "stock_dividend",
        .amount_str = "0",
        .quantity_str = "100",
        .currency = "CNY",
        .date = "2026-03-01 10:00:00",
    };
    assert(tx_usecase_create(pool, &bonus_cmd, &tres) == 0);

    /* DRIP +25 @ 20.00 (amount_str omitted/0 -> auto 500.00) -> 525 shares, cost 10500 */
    create_tx_cmd_t drip_cmd = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = stock_id,
        .linked_asset_id = cash_id,
        .type = "drip",
        .amount_str = "0",
        .price_str = "20.00",
        .quantity_str = "25",
        .fee_str = "0",
        .currency = "CNY",
        .date = "2026-04-01 10:00:00",
    };
    assert(tx_usecase_create(pool, &drip_cmd, &tres) == 0);
    /* Linked cash still 40000.00 */
    fetch_asset_state(pool, cash_id, NULL, NULL, NULL, &cash_val);
    assert_money_eq(cash_val, "40000.00");

    /* Partial sell 105 @ 30.00 = 3150.00 -> cost reduced by (105/525)*10500 = 2100 -> rem 420, cost 8400 */
    create_tx_cmd_t sell_cmd = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = stock_id,
        .linked_asset_id = cash_id,
        .type = "sell",
        .amount_str = "3150.00",
        .price_str = "30.00",
        .quantity_str = "105",
        .fee_str = "0",
        .currency = "CNY",
        .date = "2026-05-01 10:00:00",
    };
    assert(tx_usecase_create(pool, &sell_cmd, &tres) == 0);
    int64_t sell_tx_id = tres.created_id;

    quantity_t q;
    money_t    c, v;
    price_t    p;
    fetch_asset_state(pool, stock_id, &q, &c, &p, &v);
    assert_qty_eq(q, "420.00000000");
    assert_money_eq(c, "8400.00");

    /* Rebuild must match bit-for-bit */
    ledger_position_state_t reb = {0};
    assert(ledger_rebuild_position(pool, uid, stock_id, &reb) == 0);
    assert_qty_eq(reb.quantity, "420");
    assert_money_eq(reb.cost_basis, "8400.00");
    assert_money_eq(reb.realized_pnl, "1050.00");

    /* Delete sell then delete split? First delete sell so remaining buy/stock_div/drip works cleanly,
     * and verify snapshot invalidation when inserting backdated split */
    delete_tx_cmd_t del_sell = {.user_id = uid, .tx_id = sell_tx_id};
    assert(tx_usecase_delete(pool, &del_sell, &tres) == 0);
    fetch_asset_state(pool, stock_id, &q, &c, NULL, NULL);
    assert_qty_eq(q, "525.00000000");
    assert_money_eq(c, "10500.00");

    /* Save snapshot at 2026-03-15, then delete split (2026-02-01) -> snapshot invalidated & qty = 100+100+25 = 225 */
    ledger_position_state_t snap_pos = {
        .asset_id = stock_id,
        .quantity = quantity_from_decimal(decimal_from_int(500)),
        .cost_basis = money_from_decimal(decimal_from_int(10000), CURRENCY_CNY),
        .net_value = price_from_decimal(decimal_from_int(20), CURRENCY_CNY),
        .current_value = money_from_decimal(decimal_from_int(10000), CURRENCY_CNY),
        .realized_pnl = money_zero(CURRENCY_CNY),
        .unrealized_pnl = money_zero(CURRENCY_CNY),
    };
    assert(ledger_snapshot_save(pool,
                                uid,
                                stock_id,
                                "2026-03-15",
                                &snap_pos,
                                money_from_decimal(decimal_from_int(10000), CURRENCY_CNY),
                                "2026-03-01 10:00:00",
                                99,
                                NULL) == 0);
    delete_tx_cmd_t del_split = {.user_id = uid, .tx_id = split_tx_id};
    assert(tx_usecase_delete(pool, &del_split, &tres) == 0);

    csilk_json_t* snap = NULL;
    assert(ledger_snapshot_get_latest(pool, uid, stock_id, NULL, &snap) == 0);
    assert(snap == NULL);

    fetch_asset_state(pool, stock_id, &q, &c, NULL, NULL);
    assert_qty_eq(q, "225.00000000");
    assert_money_eq(c, "10500.00");
    printf("    ✓ Weighted-average corporate actions + rebuild + snapshot invalidation verified.\n");
}

static void
test_fifo_lots_and_validation(csilk_db_pool_t* pool,
                              int64_t          uid,
                              int64_t          lid,
                              int64_t          cash_id,
                              int64_t          fifo_id)
{
    printf("  3. Testing FIFO lot scaling/creation & validation guards...\n");
    tx_usecase_result_t tres = {0};

    /* Validation guards: non-investment asset rejected, split ratio <= 1 rejected */
    create_tx_cmd_t bad_target = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = cash_id,
        .type = "split",
        .amount_str = "0",
        .quantity_str = "2",
        .currency = "CNY",
        .date = "2026-01-05 10:00:00",
    };
    assert(tx_usecase_create(pool, &bad_target, &tres) < 0);

    create_tx_cmd_t bad_ratio = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = fifo_id,
        .type = "split",
        .amount_str = "0",
        .quantity_str = "1",
        .currency = "CNY",
        .date = "2026-01-05 10:00:00",
    };
    assert(tx_usecase_create(pool, &bad_ratio, &tres) < 0);

    /* Lot 1: buy 150 @ 10.00 = 1500.00 */
    create_tx_cmd_t buy1 = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = fifo_id,
        .type = "buy",
        .amount_str = "1500.00",
        .price_str = "10.00",
        .quantity_str = "150",
        .currency = "CNY",
        .date = "2026-01-10 10:00:00",
    };
    assert(tx_usecase_create(pool, &buy1, &tres) == 0);

    /* Lot 2: buy 150 @ 20.00 = 3000.00 */
    create_tx_cmd_t buy2 = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = fifo_id,
        .type = "buy",
        .amount_str = "3000.00",
        .price_str = "20.00",
        .quantity_str = "150",
        .currency = "CNY",
        .date = "2026-01-15 10:00:00",
    };
    assert(tx_usecase_create(pool, &buy2, &tres) == 0);

    /* Split 2 -> Lot 1: 300 @ 5.00, Lot 2: 300 @ 10.00 */
    create_tx_cmd_t split = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = fifo_id,
        .type = "split",
        .amount_str = "0",
        .quantity_str = "2",
        .currency = "CNY",
        .date = "2026-02-01 10:00:00",
    };
    assert(tx_usecase_create(pool, &split, &tres) == 0);

    /* Reverse split 3 -> Lot 1: 100 @ 15.00, Lot 2: 100 @ 30.00 */
    create_tx_cmd_t rev_split = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = fifo_id,
        .type = "reverse_split",
        .amount_str = "0",
        .quantity_str = "3",
        .currency = "CNY",
        .date = "2026-02-15 10:00:00",
    };
    assert(tx_usecase_create(pool, &rev_split, &tres) == 0);
    int64_t rev_id = tres.created_id;

    csilk_json_t* lots = tx_lots_get_open(pool, uid, fifo_id);
    assert(lots && csilk_json_array_size(lots) == 2);
    assert_qty_eq(db_get_quantity(csilk_json_array_get(lots, 0), "remaining_quantity"),
                  "100.00000000");
    assert_price_eq(db_get_price(csilk_json_array_get(lots, 0), "cost_per_unit", CURRENCY_CNY),
                    "15.00000000");
    assert_price_eq(db_get_price(csilk_json_array_get(lots, 1), "cost_per_unit", CURRENCY_CNY),
                    "30.00000000");
    csilk_json_free(lots);

    /* Stock dividend +20 (0-cost lot) + DRIP +10 @ 25.00 */
    create_tx_cmd_t sdiv = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = fifo_id,
        .type = "stock_dividend",
        .amount_str = "0",
        .quantity_str = "20",
        .currency = "CNY",
        .date = "2026-03-01 10:00:00",
    };
    assert(tx_usecase_create(pool, &sdiv, &tres) == 0);

    create_tx_cmd_t drip = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = fifo_id,
        .type = "drip",
        .amount_str = "250.00",
        .price_str = "25.00",
        .quantity_str = "10",
        .currency = "CNY",
        .date = "2026-03-10 10:00:00",
    };
    assert(tx_usecase_create(pool, &drip, &tres) == 0);

    /* Sell 150 @ 40.00 = 6000.00 -> consumes Lot 1 (100 * 15 = 1500) + half of Lot 2 (50 * 30 = 1500) -> cost_red 3000, realized 3000 */
    create_tx_cmd_t sell = {
        .user_id = uid,
        .ledger_id = lid,
        .asset_id = fifo_id,
        .type = "sell",
        .amount_str = "6000.00",
        .price_str = "40.00",
        .quantity_str = "150",
        .currency = "CNY",
        .date = "2026-04-01 10:00:00",
    };
    assert(tx_usecase_create(pool, &sell, &tres) == 0);
    int64_t sell_id = tres.created_id;

    /* Total remaining: 50 (Lot2 @30 = 1500) + 20 (@0) + 10 (@25 = 250) = 80 shares, cost 1750 */
    ledger_position_state_t state = {0};
    assert(ledger_rebuild_position(pool, uid, fifo_id, &state) == 0);
    assert_qty_eq(state.quantity, "80");
    assert_money_eq(state.cost_basis, "1750.00");
    assert_money_eq(state.realized_pnl, "3000.00");

    /* Delete sell and reverse_split -> rebuild restores split-2 state (300+300+20+10 = 630 shares) */
    delete_tx_cmd_t d1 = {.user_id = uid, .tx_id = sell_id};
    assert(tx_usecase_delete(pool, &d1, &tres) == 0);
    delete_tx_cmd_t d2 = {.user_id = uid, .tx_id = rev_id};
    assert(tx_usecase_delete(pool, &d2, &tres) == 0);

    quantity_t q;
    money_t    c;
    fetch_asset_state(pool, fifo_id, &q, &c, NULL, NULL);
    assert_qty_eq(q, "630.00000000");
    assert_money_eq(c, "4750.00");
    printf("    ✓ FIFO corporate actions + rebuild + reverse verified.\n");
}

int
main(void)
{
    printf("=== Running Unit Test: Corporate Actions ===\n");
    ledger_register_balance_hooks();
    test_pure_math();

    const char* db_file = "/tmp/test_corporate_actions.db";
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_file, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_corporate_actions_jwt_secret_32b", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_file);
    assert(pool != NULL);

    int64_t uid = 0, lid = 0, cash_id = 0, wa_id = 0, fifo_id = 0;
    setup_user_and_assets(pool, "corp_tester", &uid, &lid, &cash_id, &wa_id, &fifo_id);
    test_weighted_average_e2e_and_rebuild(pool, uid, lid, cash_id, wa_id);
    test_fifo_lots_and_validation(pool, uid, lid, cash_id, fifo_id);

    printf("All corporate action tests passed!\n");
    return 0;
}
