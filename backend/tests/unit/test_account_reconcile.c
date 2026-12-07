#include "application/account/reconcile_usecases.h"
#include "application/account/usecases.h"
#include "application/asset/commands.h"
#include "application/asset/dtos.h"
#include "application/asset/usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "config/secret.h"
#include "core/financial/decimal.h"
#include "core/ledger/ledger_engine.h"
#include "csilk/csilk.h"
#include "domain/auth/repository.h"
#include "infrastructure/repositories/asset_repo_impl.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_acct_reconcile.db";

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
    config_secret_set_test_override("JWT_SECRET", "test_jwt_secret_acct_reconcile_32!");

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    return pool;
}

static void
teardown_db(void)
{
    unlink(TEST_DB_PATH);
    char shm[256], wal[256];
    snprintf(shm, sizeof(shm), "%s-shm", TEST_DB_PATH);
    snprintf(wal, sizeof(wal), "%s-wal", TEST_DB_PATH);
    unlink(shm);
    unlink(wal);
    config_secret_clear_test_overrides();
    config_secret_set_test_mode(false);
}

static int64_t
create_cat(csilk_db_pool_t* pool,
           int64_t          user_id,
           int64_t          ledger_id,
           const char*      name,
           const char*      asset_type)
{
    char uid_s[32], lid_s[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)user_id);
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)ledger_id);
    csilk_json_t* r = csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (user_id, ledger_id, name, type, asset_type) VALUES "
        "(?, ?, ?, 'asset', ?) RETURNING id;",
        (const char*[]){uid_s, lid_s, name, asset_type, NULL});
    assert(r && csilk_json_array_size(r) == 1);
    int64_t id = db_get_int(csilk_json_array_get(r, 0), "id");
    csilk_json_free(r);
    assert(id > 0);
    return id;
}

static void
assert_asset_value_eq(csilk_db_pool_t* pool, int64_t user_id, int64_t asset_id, const char* expected)
{
    csilk_json_t* raw = asset_get_raw(pool, user_id, asset_id);
    assert(raw && csilk_json_array_size(raw) == 1);
    decimal_t got = db_get_decimal(csilk_json_array_get(raw, 0), "current_value");
    decimal_t exp = decimal_zero();
    assert(decimal_from_string(expected, &exp) == DECIMAL_OK);
    assert(decimal_cmp(got, exp) == 0);
    csilk_json_free(raw);
}

int
main(void)
{
    setenv("MINEFOLIO_MARKET_MOCK", "1", 1);
    ledger_register_balance_hooks();
    csilk_db_pool_t* pool = setup_db();

    int64_t owner_id = 0, viewer_id = 0, masked_id = 0;
    assert(mf_auth_repo_create(pool, "rec_owner", "hash_owner_1234", &owner_id) == 0);
    assert(mf_auth_repo_create(pool, "rec_viewer", "hash_viewer_1234", &viewer_id) == 0);
    assert(mf_auth_repo_create(pool, "rec_masked", "hash_masked_1234", &masked_id) == 0);

    int64_t ledger_id = ledger_get_default(pool, owner_id);
    assert(ledger_id > 0);

    char lid_s[32], vid_s[32], mid_s[32];
    snprintf(lid_s, sizeof(lid_s), "%lld", (long long)ledger_id);
    snprintf(vid_s, sizeof(vid_s), "%lld", (long long)viewer_id);
    snprintf(mid_s, sizeof(mid_s), "%lld", (long long)masked_id);
    csilk_db_exec_param(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (?, ?, 'editor'), (?, ?, 'editor');",
        (const char*[]){lid_s, vid_s, lid_s, mid_s, NULL});

    int64_t cat_cash = create_cat(pool, owner_id, ledger_id, "银行活期", "cash");
    int64_t cat_cc = create_cat(pool, owner_id, ledger_id, "信用卡", "credit_card");
    int64_t cat_stk = create_cat(pool, owner_id, ledger_id, "股票", "stock");

    account_usecase_result_t acres = {0};
    create_account_cmd_t     ac_main = {.user_id = owner_id,
                                        .ledger_id = ledger_id,
                                        .name = "招商银行",
                                        .institution = "bank_card",
                                        .currency = "CNY"};
    assert(account_usecase_create(pool, &ac_main, &acres) == 0);
    int64_t acct_id = acres.id;

    assert(account_permission_usecase_set(
               pool, owner_id, ledger_id, acct_id, viewer_id, "viewer", 0, 0, &acres) == 0);
    assert(account_permission_usecase_set(
               pool, owner_id, ledger_id, acct_id, masked_id, "operator", 1, 0, &acres) == 0);

    asset_usecase_result_t ares = {0};
    create_asset_cmd_t     as_cash = {.user_id = owner_id,
                                      .ledger_id = ledger_id,
                                      .category_id = cat_cash,
                                      .account_id = acct_id,
                                      .name = "招行一卡通",
                                      .current_value_str = "1000.00",
                                      .currency = "CNY"};
    create_asset_cmd_t     as_cc = {.user_id = owner_id,
                                    .ledger_id = ledger_id,
                                    .category_id = cat_cc,
                                    .account_id = acct_id,
                                    .name = "招行信用卡",
                                    .current_value_str = "2000.00",
                                    .currency = "CNY"};
    create_asset_cmd_t     as_stk = {.user_id = owner_id,
                                     .ledger_id = ledger_id,
                                     .category_id = cat_stk,
                                     .account_id = acct_id,
                                     .name = "招商银行股票",
                                     .symbol = "600036",
                                     .current_value_str = "5000.00",
                                     .currency = "CNY"};
    assert(asset_usecase_create(pool, &as_cash, &ares) == 0);
    int64_t cash_id = ares.id;
    assert(asset_usecase_create(pool, &as_cc, &ares) == 0);
    int64_t cc_id = ares.id;
    assert(asset_usecase_create(pool, &as_stk, &ares) == 0);
    int64_t stk_id = ares.id;

    /* 1. Initial empty preview returns all assets in account, marking stock non-reconcilable */
    csilk_json_t* init_prev = NULL;
    int           err_code = 0;
    char          err_buf[256] = {0};
    assert(account_reconcile_usecase_preview(
               pool, owner_id, ledger_id, acct_id, NULL, &init_prev, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(init_prev, "matched_count") == 2);
    assert(db_get_int(init_prev, "unsupported_count") == 1);
    csilk_json_free(init_prev);

    /* 2. Preview cash surplus (1000 -> 1125.50) & credit card debt increase (2000 -> 2350.00) */
    char req_up[512];
    snprintf(req_up,
             sizeof(req_up),
             "{\"reconcile_date\":\"2026-12-06\",\"batch_id\":\"batch_up_1\",\"items\":["
             "{\"asset_id\":%lld,\"statement_balance\":\"1125.50\"},"
             "{\"asset_id\":%lld,\"statement_balance\":\"2350.00\"}"
             "]}",
             (long long)cash_id,
             (long long)cc_id);
    csilk_json_t* j_up = csilk_json_parse(req_up);
    csilk_json_t* prev_up = NULL;
    assert(account_reconcile_usecase_preview(
               pool, owner_id, ledger_id, acct_id, j_up, &prev_up, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(prev_up, "needs_adjustment_count") == 2);
    const csilk_json_t* p0 = csilk_json_array_get(csilk_json_get(prev_up, "items"), 0);
    const csilk_json_t* p1 = csilk_json_array_get(csilk_json_get(prev_up, "items"), 1);
    assert(strcmp(csilk_json_get_string(p0, "tx_type"), "deposit") == 0);
    assert(strcmp(csilk_json_get_string(p1, "tx_type"), "withdrawal") == 0);
    csilk_json_free(prev_up);

    /* Commit up + idempotent replay */
    csilk_json_t* com_up1 = NULL;
    assert(account_reconcile_usecase_commit(
               pool, owner_id, ledger_id, acct_id, j_up, &com_up1, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(com_up1, "reconciled_count") == 2);
    assert(db_get_int(com_up1, "skipped_count") == 0);
    csilk_json_free(com_up1);

    assert_asset_value_eq(pool, owner_id, cash_id, "1125.50");
    assert_asset_value_eq(pool, owner_id, cc_id, "2350.00");

    csilk_json_t* com_up2 = NULL;
    assert(account_reconcile_usecase_commit(
               pool, owner_id, ledger_id, acct_id, j_up, &com_up2, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(com_up2, "reconciled_count") == 0);
    assert(db_get_int(com_up2, "skipped_count") == 2);
    csilk_json_free(com_up2);
    csilk_json_free(j_up);

    /* 3. Reconcile cash down (1125.50 -> 1000.25) & credit card debt down (2350 -> 1800.00) + matched */
    char req_dn[512];
    snprintf(req_dn,
             sizeof(req_dn),
             "{\"reconcile_date\":\"2026-12-06\",\"note\":\"月末对账\",\"items\":["
             "{\"asset_id\":%lld,\"statement_balance\":\"1000.25\"},"
             "{\"asset_id\":%lld,\"statement_balance\":\"1800.00\"}"
             "]}",
             (long long)cash_id,
             (long long)cc_id);
    csilk_json_t* j_dn = csilk_json_parse(req_dn);
    csilk_json_t* com_dn = NULL;
    assert(account_reconcile_usecase_commit(
               pool, owner_id, ledger_id, acct_id, j_dn, &com_dn, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(com_dn, "reconciled_count") == 2);
    csilk_json_free(com_dn);
    csilk_json_free(j_dn);

    assert_asset_value_eq(pool, owner_id, cash_id, "1000.25");
    assert_asset_value_eq(pool, owner_id, cc_id, "1800.00");

    /* 4. Matched (zero delta) creates 0 transactions */
    char req_eq[256];
    snprintf(req_eq,
             sizeof(req_eq),
             "{\"items\":[{\"asset_id\":%lld,\"statement_balance\":\"1000.25\"}]}",
             (long long)cash_id);
    csilk_json_t* j_eq = csilk_json_parse(req_eq);
    csilk_json_t* com_eq = NULL;
    assert(account_reconcile_usecase_commit(
               pool, owner_id, ledger_id, acct_id, j_eq, &com_eq, &err_code, err_buf, sizeof(err_buf)) ==
           0);
    assert(db_get_int(com_eq, "reconciled_count") == 0);
    assert(db_get_int(com_eq, "matched_count") == 1);
    csilk_json_free(com_eq);
    csilk_json_free(j_eq);

    /* 5. Investment asset commit rejected with 1002 */
    char req_inv[256];
    snprintf(req_inv,
             sizeof(req_inv),
             "{\"items\":[{\"asset_id\":%lld,\"statement_balance\":\"6000\"}]}",
             (long long)stk_id);
    csilk_json_t* j_inv = csilk_json_parse(req_inv);
    csilk_json_t* com_inv = NULL;
    assert(account_reconcile_usecase_commit(
               pool, owner_id, ledger_id, acct_id, j_inv, &com_inv, &err_code, err_buf, sizeof(err_buf)) !=
           0);
    assert(err_code == 1002);
    csilk_json_free(j_inv);

    /* 6. RBAC guards: viewer rejected (1004), balance-masked operator rejected (1004) */
    csilk_json_t* rbac_out = NULL;
    assert(account_reconcile_usecase_preview(
               pool, viewer_id, ledger_id, acct_id, NULL, &rbac_out, &err_code, err_buf, sizeof(err_buf)) !=
           0);
    assert(err_code == 1004);
    assert(account_reconcile_usecase_preview(
               pool, masked_id, ledger_id, acct_id, NULL, &rbac_out, &err_code, err_buf, sizeof(err_buf)) !=
           0);
    assert(err_code == 1004);

    teardown_db();
    printf("PASS: test_account_reconcile completed successfully\n");
    return 0;
}
