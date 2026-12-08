#include "services/market/exchange_rate_service.h"
#include "core/ledger/ledger_engine.h"
#include "application/transfer/usecases.h"
#include "application/transaction/commands.h"
#include "application/transaction/usecases.h"
#include "domain/auth/repository.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "csilk/drivers/db.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static double
query_asset_balance(csilk_db_pool_t* pool, int64_t asset_id)
{
    char aid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    csilk_json_t* res = csilk_db_query_param_json(
        pool, "SELECT current_value FROM assets WHERE id=?", (const char*[]){aid_str, NULL});
    assert(res && csilk_json_array_size(res) > 0);
    double val = db_get_num(csilk_json_array_get(res, 0), "current_value");
    csilk_json_free(res);
    return val;
}

static void
test_cross_currency_transfer_fx_and_reversal(void)
{
    printf("--- Running Cross-Currency Transfer FX Persistence & Reversal Tests ---\n");
    const char* test_db = "/tmp/test_fx_transfer_reversal.db";
    unlink(test_db);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", test_db);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_fx_semantics_32bytes_long!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);

    int64_t user_id = 0;
    assert(mf_auth_repo_create(pool, "fx_transfer_user", "hash_123", &user_id) == 0 &&
           user_id > 0);

    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    csilk_json_t* led_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency, is_default) "
        "VALUES (?, 'FX Test Ledger', 'CNY', 1) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(led_res && csilk_json_array_size(led_res) > 0);
    int64_t ledger_id = db_get_int(csilk_json_array_get(led_res, 0), "id");
    csilk_json_free(led_res);

    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
               (const char*[]){lid_str, uid_str, NULL}) == 0);

    csilk_json_t* cat_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Cash', 'asset', 'cash', 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, lid_str, NULL});
    assert(cat_res && csilk_json_array_size(cat_res) > 0);
    int64_t cat_id = db_get_int(csilk_json_array_get(cat_res, 0), "id");
    csilk_json_free(cat_res);

    char cat_str[32];
    snprintf(cat_str, sizeof(cat_str), "%lld", (long long)cat_id);

    csilk_json_t* usd_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'USD Wallet', 1000.0, 'USD', ?) RETURNING id",
        (const char*[]){uid_str, cat_str, lid_str, NULL});
    assert(usd_res && csilk_json_array_size(usd_res) > 0);
    int64_t usd_asset_id = db_get_int(csilk_json_array_get(usd_res, 0), "id");
    csilk_json_free(usd_res);

    csilk_json_t* cny_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'CNY Wallet', 0.0, 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, cat_str, lid_str, NULL});
    assert(cny_res && csilk_json_array_size(cny_res) > 0);
    int64_t cny_asset_id = db_get_int(csilk_json_array_get(cny_res, 0), "id");
    csilk_json_free(cny_res);

    assert(exchange_rate_set("USD", 7.20) == 0);

    /* Case 1: Normal cross-currency transfer persists fx_rate_to_cny and reverses accurately */
    create_transfer_cmd_t cmd = {
        .user_id = user_id,
        .from_asset_id = usd_asset_id,
        .to_asset_id = cny_asset_id,
        .amount_str = "100.00",
        .currency = "USD",
        .transfer_date = "2026-10-15",
        .note = "USD to CNY transfer",
        .ledger_id = ledger_id,
    };
    transfer_usecase_result_t tres = {0};
    assert(transfer_usecase_create(pool, &cmd, &tres) == 0);

    assert(fabs(query_asset_balance(pool, usd_asset_id) - 900.0) < 1e-2);
    assert(fabs(query_asset_balance(pool, cny_asset_id) - 720.0) < 1e-2);

    char usd_id_str[32], cny_id_str[32];
    snprintf(usd_id_str, sizeof(usd_id_str), "%lld", (long long)usd_asset_id);
    snprintf(cny_id_str, sizeof(cny_id_str), "%lld", (long long)cny_asset_id);

    csilk_json_t* out_rows = csilk_db_query_param_json(
        pool,
        "SELECT id, fx_rate_to_cny FROM transactions "
        "WHERE user_id=? AND asset_id=? AND transaction_type='transfer_out' "
        "ORDER BY id DESC LIMIT 1",
        (const char*[]){uid_str, usd_id_str, NULL});
    assert(out_rows && csilk_json_array_size(out_rows) > 0);
    int64_t out_tx_id = db_get_int(csilk_json_array_get(out_rows, 0), "id");
    double  out_fx = db_get_num(csilk_json_array_get(out_rows, 0), "fx_rate_to_cny");
    csilk_json_free(out_rows);
    assert(fabs(out_fx - 7.20) < 1e-4);

    csilk_json_t* in_rows = csilk_db_query_param_json(
        pool,
        "SELECT fx_rate_to_cny FROM transactions "
        "WHERE user_id=? AND asset_id=? AND transaction_type='transfer_in' "
        "ORDER BY id DESC LIMIT 1",
        (const char*[]){uid_str, cny_id_str, NULL});
    assert(in_rows && csilk_json_array_size(in_rows) > 0);
    double in_fx = db_get_num(csilk_json_array_get(in_rows, 0), "fx_rate_to_cny");
    csilk_json_free(in_rows);
    assert(fabs(in_fx - 7.20) < 1e-4);

    delete_tx_cmd_t     dcmd = {.user_id = user_id, .tx_id = out_tx_id};
    tx_usecase_result_t dres = {0};
    assert(tx_usecase_delete(pool, &dcmd, &dres) == 0);

    assert(fabs(query_asset_balance(pool, usd_asset_id) - 1000.0) < 1e-2);
    assert(fabs(query_asset_balance(pool, cny_asset_id) - 0.0) < 1e-2);

    /* Case 2: Legacy row with defaulted fx_rate_to_cny=1.0 on non-CNY transfer reverses cleanly */
    assert(transfer_usecase_create(pool, &cmd, &tres) == 0);
    assert(fabs(query_asset_balance(pool, usd_asset_id) - 900.0) < 1e-2);
    assert(fabs(query_asset_balance(pool, cny_asset_id) - 720.0) < 1e-2);

    out_rows = csilk_db_query_param_json(
        pool,
        "SELECT id FROM transactions "
        "WHERE user_id=? AND asset_id=? AND transaction_type='transfer_out' "
        "ORDER BY id DESC LIMIT 1",
        (const char*[]){uid_str, usd_id_str, NULL});
    assert(out_rows && csilk_json_array_size(out_rows) > 0);
    out_tx_id = db_get_int(csilk_json_array_get(out_rows, 0), "id");
    csilk_json_free(out_rows);

    char out_id_str[32];
    snprintf(out_id_str, sizeof(out_id_str), "%lld", (long long)out_tx_id);
    assert(csilk_db_exec_param(
               pool,
               "UPDATE transactions SET fx_rate_to_cny = 1.0 WHERE id = ? AND user_id = ?",
               (const char*[]){out_id_str, uid_str, NULL}) == 0);

    dcmd.tx_id = out_tx_id;
    memset(&dres, 0, sizeof(dres));
    assert(tx_usecase_delete(pool, &dcmd, &dres) == 0);

    assert(fabs(query_asset_balance(pool, usd_asset_id) - 1000.0) < 1e-2);
    assert(fabs(query_asset_balance(pool, cny_asset_id) - 0.0) < 1e-2);

    csilk_db_pool_free(pool);
    config_secret_clear_test_overrides();
    unlink(test_db);
}

static void
test_ledger_apply_tx_rejects_unknown_currency(void)
{
    printf("--- Running Ledger Unknown Currency Fail-Closed Tests ---\n");
    const char* test_db = "/tmp/test_fx_unknown_ledger.db";
    unlink(test_db);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", test_db);
    snprintf(wal, sizeof(wal), "%s-wal", test_db);
    unlink(shm);
    unlink(wal);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", test_db);
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_fx_semantics_32bytes_long!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);

    int64_t user_id = 0;
    assert(mf_auth_repo_create(pool, "fx_unknown_user", "hash_123", &user_id) == 0 &&
           user_id > 0);
    char uid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);

    csilk_json_t* led_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (owner_id, name, currency, is_default) "
        "VALUES (?, 'Unknown FX Ledger', 'CNY', 1) RETURNING id",
        (const char*[]){uid_str, NULL});
    assert(led_res && csilk_json_array_size(led_res) > 0);
    int64_t ledger_id = db_get_int(csilk_json_array_get(led_res, 0), "id");
    csilk_json_free(led_res);

    char lid_str[32];
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);
    assert(csilk_db_exec_param(
               pool,
               "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'owner')",
               (const char*[]){lid_str, uid_str, NULL}) == 0);

    csilk_json_t* cash_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Cash', 'asset', 'cash', 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, lid_str, NULL});
    int64_t cash_cid = db_get_int(csilk_json_array_get(cash_cat, 0), "id");
    csilk_json_free(cash_cat);

    csilk_json_t* stk_cat = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, name, type, asset_type, currency, ledger_id) "
        "VALUES (?, 'Stock', 'asset', 'stock', 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, lid_str, NULL});
    int64_t stk_cid = db_get_int(csilk_json_array_get(stk_cat, 0), "id");
    csilk_json_free(stk_cat);

    char ccid_s[32], scid_s[32];
    snprintf(ccid_s, sizeof(ccid_s), "%lld", (long long)cash_cid);
    snprintf(scid_s, sizeof(scid_s), "%lld", (long long)stk_cid);

    csilk_json_t* bank_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, 'CNY Bank', 1000.0, 'CNY', ?) RETURNING id",
        (const char*[]){uid_str, ccid_s, lid_str, NULL});
    int64_t bank_id = db_get_int(csilk_json_array_get(bank_res, 0), "id");
    csilk_json_free(bank_res);

    csilk_json_t* stk_res = csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (user_id, category_id, name, current_value, quantity, net_value, "
        "cost_basis, currency, ledger_id) VALUES (?, ?, 'CNY Stock', 0.0, 0.0, 10.0, 0.0, 'CNY', ?) "
        "RETURNING id",
        (const char*[]){uid_str, scid_s, lid_str, NULL});
    int64_t stk_id = db_get_int(csilk_json_array_get(stk_res, 0), "id");
    csilk_json_free(stk_res);

    currency_t unk = currency_from_str("ZZZ");
    money_t    unk_amt, unk_fee;
    assert(money_from_double(100.0, unk, &unk_amt) == DECIMAL_OK);
    unk_fee = money_zero(unk);

    ledger_tx_t dep_tx = {.user_id = user_id,
                          .ledger_id = ledger_id,
                          .asset_id = bank_id,
                          .category_id = cash_cid,
                          .type = LEDGER_TX_DEPOSIT,
                          .type_str = "deposit",
                          .amount = unk_amt,
                          .price = price_zero(unk),
                          .quantity = quantity_zero(),
                          .fee = unk_fee,
                          .tx_date = "2026-10-15 12:00:00"};
    assert(ledger_apply_tx(pool, &dep_tx) == LEDGER_ERR_FX_UNAVAILABLE);
    assert(dep_tx.id == 0);
    assert(fabs(query_asset_balance(pool, bank_id) - 1000.0) < 1e-4);

    price_t    unk_price;
    quantity_t unk_qty;
    assert(price_from_double(10.0, 2, unk, &unk_price) == DECIMAL_OK);
    assert(quantity_from_double(10.0, 4, &unk_qty) == DECIMAL_OK);
    ledger_tx_t buy_tx = {.user_id = user_id,
                          .ledger_id = ledger_id,
                          .asset_id = stk_id,
                          .linked_asset_id = bank_id,
                          .category_id = stk_cid,
                          .type = LEDGER_TX_BUY,
                          .type_str = "buy",
                          .amount = unk_amt,
                          .price = unk_price,
                          .quantity = unk_qty,
                          .fee = unk_fee,
                          .tx_date = "2026-10-15 12:00:00"};
    assert(ledger_apply_tx(pool, &buy_tx) == LEDGER_ERR_FX_UNAVAILABLE);
    assert(buy_tx.id == 0);
    assert(fabs(query_asset_balance(pool, bank_id) - 1000.0) < 1e-4);
    assert(fabs(query_asset_balance(pool, stk_id) - 0.0) < 1e-4);

    csilk_json_t* tx_cnt = csilk_db_query_param_json(
        pool, "SELECT COUNT(*) AS cnt FROM transactions WHERE user_id=?", (const char*[]){uid_str, NULL});
    assert(tx_cnt && db_get_int(csilk_json_array_get(tx_cnt, 0), "cnt") == 0);
    csilk_json_free(tx_cnt);

    /* Pin explicit historical rates for KRW/TWD so expectations don't depend on
     * the static g_rates defaults (10000*0.005 + 1000*0.2 on top of 1000). */
    assert(csilk_db_exec(
               pool,
               "INSERT INTO exchange_rate_history (rate_date, base_currency, target_currency, rate) "
               "VALUES ('2026-10-14', 'CNY', 'KRW', 0.005000), "
               "       ('2026-10-14', 'CNY', 'TWD', 0.200000)") == 0);

    /* KRW & TWD are registered fiat currencies and convert using their FX rates (not 1.0) */
    currency_t krw = currency_from_str("KRW");
    currency_t twd = currency_from_str("TWD");
    money_t    krw_amt, twd_amt;
    assert(money_from_double(10000.0, krw, &krw_amt) == DECIMAL_OK);
    assert(money_from_double(1000.0, twd, &twd_amt) == DECIMAL_OK);

    ledger_tx_t krw_tx = {.user_id = user_id,
                          .ledger_id = ledger_id,
                          .asset_id = bank_id,
                          .category_id = cash_cid,
                          .type = LEDGER_TX_DEPOSIT,
                          .type_str = "deposit",
                          .amount = krw_amt,
                          .price = price_zero(krw),
                          .quantity = quantity_zero(),
                          .fee = money_zero(krw),
                          .tx_date = "2026-10-15 12:00:00"};
    assert(ledger_apply_tx(pool, &krw_tx) == 0);
    assert(fabs(query_asset_balance(pool, bank_id) - 1050.0) < 1e-2);

    ledger_tx_t twd_tx = {.user_id = user_id,
                          .ledger_id = ledger_id,
                          .asset_id = bank_id,
                          .category_id = cash_cid,
                          .type = LEDGER_TX_DEPOSIT,
                          .type_str = "deposit",
                          .amount = twd_amt,
                          .price = price_zero(twd),
                          .quantity = quantity_zero(),
                          .fee = money_zero(twd),
                          .tx_date = "2026-10-15 12:00:00"};
    assert(ledger_apply_tx(pool, &twd_tx) == 0);
    assert(fabs(query_asset_balance(pool, bank_id) - 1250.0) < 1e-2);

    /* BTC without historical rate fails closed with explicit FX error message at usecase */
    currency_t btc = currency_from_str("BTC");
    money_t    btc_amt;
    assert(money_from_double(0.1, btc, &btc_amt) == DECIMAL_OK);
    ledger_tx_t btc_tx = {.user_id = user_id,
                          .ledger_id = ledger_id,
                          .asset_id = bank_id,
                          .category_id = cash_cid,
                          .type = LEDGER_TX_DEPOSIT,
                          .type_str = "deposit",
                          .amount = btc_amt,
                          .price = price_zero(btc),
                          .quantity = quantity_zero(),
                          .fee = money_zero(btc),
                          .tx_date = "2026-10-15 12:00:00"};
    assert(ledger_apply_tx(pool, &btc_tx) == LEDGER_ERR_FX_UNAVAILABLE);

    create_tx_cmd_t btc_cmd = {.user_id = user_id,
                               .ledger_id = ledger_id,
                               .asset_id = bank_id,
                               .category_id = cash_cid,
                               .type = "deposit",
                               .amount_str = "0.1",
                               .price_str = "0",
                               .quantity_str = "0",
                               .fee_str = "0",
                               .currency = "BTC",
                               .note = "btc no rate",
                               .date = "2026-10-15 12:00:00"};
    tx_usecase_result_t btc_res = {0};
    assert(tx_usecase_create(pool, &btc_cmd, &btc_res) != 0);
    assert(btc_res.code == 1002);
    assert(strstr(btc_res.message, "缺少可用汇率") != NULL);

    /* Manual FX maintenance must also work for unregistered currencies (BTC):
     * exchange_rate_set persists via exchange_rate_set_decimal into history. */
    assert(exchange_rate_set("BTC", 500000.0) == 0);
    double btc_rate = 0.0;
    assert(exchange_rate_get_to_cny_safe("BTC", &btc_rate) == 0 && btc_rate > 0.0);
    assert(ledger_apply_tx(pool, &btc_tx) == 0);
    assert(fabs(query_asset_balance(pool, bank_id) - 51250.0) < 1e-2);

    csilk_db_pool_free(pool);
    config_secret_clear_test_overrides();
    unlink(test_db);
    unlink(shm);
    unlink(wal);
}

int main(void) {
    ledger_register_balance_hooks();
    // 1. Known currencies must succeed with code 0
    double rate = 0.0;
    int rc = exchange_rate_get_to_cny_safe("CNY", &rate);
    assert(rc == 0 && rate == 1.0);

    rc = exchange_rate_get_to_cny_safe("USD", &rate);
    assert(rc == 0 && rate > 0.0);

    rc = exchange_rate_get_to_cny_safe("HKD", &rate);
    assert(rc == 0 && rate > 0.0);

    rc = exchange_rate_get_to_cny_safe("KRW", &rate);
    assert(rc == 0 && rate > 0.0);

    rc = exchange_rate_get_to_cny_safe("TWD", &rate);
    assert(rc == 0 && rate > 0.0);

    // 2. Unknown currency must return -1 in safe mode
    rc = exchange_rate_get_to_cny_safe("XYZ_UNKNOWN", &rate);
    assert(rc == -1);

    // 3. NULL or empty currency must return -1 in safe mode
    rc = exchange_rate_get_to_cny_safe(NULL, &rate);
    assert(rc == -1);
    rc = exchange_rate_get_to_cny_safe("", &rate);
    assert(rc == -1);

    // 4. Legacy fallback function still returns 1.0 for backwards compatibility
    double fallback_rate = exchange_rate_get_to_cny("XYZ_UNKNOWN");
    assert(fallback_rate == 1.0);

    // 5. Historical or latest point-in-time FX lookup tests
    printf("--- Running Historical FX Lookup Tests ---\n");
    csilk_db_init();
    const char* test_db = "/tmp/test_fx_history.db";
    unlink(test_db);
    csilk_db_pool_t* pool = csilk_db_pool_new("sqlite", test_db);
    assert(pool != NULL);

    csilk_db_exec(pool,
        "CREATE TABLE IF NOT EXISTS exchange_rate_history ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT, "
        "rate_date TEXT NOT NULL, "
        "base_currency TEXT NOT NULL DEFAULT 'CNY', "
        "target_currency TEXT NOT NULL, "
        "rate DECIMAL(18,6) NOT NULL, "
        "created_at DATETIME DEFAULT CURRENT_TIMESTAMP, "
        "UNIQUE (rate_date, base_currency, target_currency)"
        ");");

    currency_t cny = currency_from_str("CNY");
    currency_t rmb = currency_from_str("RMB");
    currency_t usd = currency_from_str("USD");
    currency_t xyz = currency_from_str("XYZ");

    // 5.1 CNY / RMB must return 1.0 regardless of pool or date
    assert(exchange_rate_get_historical_or_latest(pool, cny, "2026-05-10") == 1.0);
    assert(exchange_rate_get_historical_or_latest(pool, rmb, "2026-05-10") == 1.0);
    assert(exchange_rate_get_historical_or_latest(NULL, cny, "2026-05-10") == 1.0);

    // 5.2 Date before any history smoothly falls back to latest rate (RF-2) without 0 or NaN
    double usd_latest = exchange_rate_get_to_cny("USD");
    double pre_hist_rate = exchange_rate_get_historical_or_latest(pool, usd, "2026-01-01");
    assert(!isnan(pre_hist_rate) && !isinf(pre_hist_rate) && pre_hist_rate > 0.0);
    assert(fabs(pre_hist_rate - usd_latest) < 1e-4);

    // 5.3 Insert historical snapshots
    csilk_db_exec(pool,
        "INSERT INTO exchange_rate_history (rate_date, base_currency, target_currency, rate) "
        "VALUES ('2026-05-10', 'CNY', 'USD', 7.150000);");
    csilk_db_exec(pool,
        "INSERT INTO exchange_rate_history (rate_date, base_currency, target_currency, rate) "
        "VALUES ('2026-05-15', 'CNY', 'USD', 7.250000);");

    // Before first record date -> fallback to latest rate
    double r_before = exchange_rate_get_historical_or_latest(pool, usd, "2026-05-09");
    assert(fabs(r_before - usd_latest) < 1e-4);

    // Exactly first record date -> 7.15
    double r_10 = exchange_rate_get_historical_or_latest(pool, usd, "2026-05-10");
    assert(fabs(r_10 - 7.15) < 1e-4);

    // Between records -> latest on or before target date -> 7.15
    double r_12 = exchange_rate_get_historical_or_latest(pool, usd, "2026-05-12");
    assert(fabs(r_12 - 7.15) < 1e-4);

    // Second record date -> 7.25
    double r_15 = exchange_rate_get_historical_or_latest(pool, usd, "2026-05-15");
    assert(fabs(r_15 - 7.25) < 1e-4);

    // After second record date -> 7.25
    double r_20 = exchange_rate_get_historical_or_latest(pool, usd, "2026-05-20");
    assert(fabs(r_20 - 7.25) < 1e-4);

    // Timestamp format prefix "2026-05-10 18:30:00" -> matches 2026-05-10 -> 7.15
    double r_time = exchange_rate_get_historical_or_latest(pool, usd, "2026-05-10 18:30:00");
    assert(fabs(r_time - 7.15) < 1e-4);

    // Missing/NULL date -> latest rate
    double r_null = exchange_rate_get_historical_or_latest(pool, usd, NULL);
    assert(fabs(r_null - usd_latest) < 1e-4);

    // Unknown currency -> fallback 1.0 (no 0 or NaN)
    double r_xyz = exchange_rate_get_historical_or_latest(pool, xyz, "2026-05-10");
    assert(!isnan(r_xyz) && !isinf(r_xyz) && r_xyz == 1.0);

    csilk_db_pool_free(pool);
    unlink(test_db);

    test_cross_currency_transfer_fx_and_reversal();
    test_ledger_apply_tx_rejects_unknown_currency();

    /* 5.4 Preload picks only latest rate_date per currency */
    {
        const char* preload_db = "/tmp/test_fx_preload.db";
        unlink(preload_db);
        csilk_db_pool_t* ppool = csilk_db_pool_new("sqlite", preload_db);
        assert(ppool != NULL);
        csilk_db_exec(ppool,
            "CREATE TABLE exchange_rate_history ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "rate_date TEXT NOT NULL, "
            "base_currency TEXT NOT NULL DEFAULT 'CNY', "
            "target_currency TEXT NOT NULL, "
            "rate DECIMAL(18,6) NOT NULL, "
            "UNIQUE (rate_date, base_currency, target_currency)"
            ");");
        csilk_db_exec(ppool,
            "INSERT INTO exchange_rate_history (rate_date, base_currency, target_currency, rate) "
            "VALUES ('2026-01-01', 'CNY', 'USD', 6.950000), "
            "       ('2026-06-01', 'CNY', 'USD', 7.310000), "
            "       ('2026-03-01', 'CNY', 'HKD', 0.890000), "
            "       ('2026-06-01', 'CNY', 'HKD', 0.940000);");

        assert(exchange_rate_preload_from_db(ppool) == 0);
        decimal_t loaded_usd = decimal_zero();
        decimal_t loaded_hkd = decimal_zero();
        assert(exchange_rate_get_to_cny_dec("USD", &loaded_usd) == 0);
        assert(exchange_rate_get_to_cny_dec("HKD", &loaded_hkd) == 0);
        assert(fabs(decimal_to_double(loaded_usd) - 7.31) < 1e-6);
        assert(fabs(decimal_to_double(loaded_hkd) - 0.94) < 1e-6);

        csilk_db_pool_free(ppool);
        unlink(preload_db);
    }

    /* 5.5 Backfill normalizes rates via decimal_from_double(6) and skips non-positive bars */
    {
        const char* backfill_db = "/tmp/test_fx_backfill_dec.db";
        unlink(backfill_db);
        csilk_db_pool_t* bpool = csilk_db_pool_new("sqlite", backfill_db);
        assert(bpool != NULL);
        assert(csilk_db_exec(
                   bpool,
                   "CREATE TABLE exchange_rate_history ("
                   "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                   "rate_date TEXT NOT NULL, "
                   "base_currency TEXT NOT NULL DEFAULT 'CNY', "
                   "target_currency TEXT NOT NULL, "
                   "rate DECIMAL(18,6) NOT NULL, "
                   "UNIQUE (rate_date, base_currency, target_currency)"
                   ");") == 0);

        setenv("MINEFOLIO_MARKET_MOCK", "1", 1);
        setenv("MINEFOLIO_MARKET_MOCK_HISTORY",
               "2026-04-01:0.0000001,2026-04-02:7.2345678,2026-04-03:-1.5",
               1);

        assert(exchange_rate_backfill_history(
                   bpool, currency_from_str("USD"), "2026-04-01", "2026-04-05") == 0);

        csilk_json_t* rows = csilk_db_query_param_json(
            bpool,
            "SELECT rate_date, CAST(rate AS TEXT) AS rate "
            "FROM exchange_rate_history WHERE target_currency = ? "
            "ORDER BY rate_date ASC",
            (const char*[]){"USD", NULL});
        assert(rows && csilk_json_array_size(rows) == 1);
        const csilk_json_t* row = csilk_json_array_get(rows, 0);
        assert(strcmp(csilk_json_get_string(row, "rate_date"), "2026-04-02") == 0);
        decimal_t expected = decimal_zero();
        assert(decimal_from_string("7.234568", &expected) == DECIMAL_OK);
        assert(decimal_cmp(db_get_decimal(row, "rate"), expected) == 0);
        csilk_json_free(rows);

        unsetenv("MINEFOLIO_MARKET_MOCK_HISTORY");
        csilk_db_pool_free(bpool);
        unlink(backfill_db);
    }

    printf("PASS: test_fx_semantics\n");
    return 0;
}
